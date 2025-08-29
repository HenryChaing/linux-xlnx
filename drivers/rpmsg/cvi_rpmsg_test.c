/*
* Copyright (C) 2015 Freescale Semiconductor, Inc.
* Copyright 2017 NXP
*
* derived from the omap-rpmsg implementation.
*
* The code contained herein is licensed under the GNU General Public
* License. You may obtain a copy of the GNU General Public License
* Version 2 or later at the following locations:
*
* http://www.opensource.org/licenses/gpl-license.html
* http://www.gnu.org/copyleft/gpl.html
*/

#include <linux/clk.h>
#include <linux/err.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_device.h>
#include <linux/of_irq.h>
#include <linux/platform_device.h>
#include <linux/rpmsg.h>
#include <linux/slab.h>
#include <linux/virtio.h>
#include <linux/virtio_ids.h>
#include <linux/virtio_ring.h>
#include <linux/virtio_config.h>
#include <linux/mailbox_client.h>
#include <linux/mailbox/zynqmp-ipi-message.h>
#include <asm/io.h>
#include <asm-generic/io.h>
#include <linux/miscdevice.h>

/*** chrdev include ***/

#include <linux/atomic.h> 
#include <linux/cdev.h> 
#include <linux/delay.h> 
#include <linux/device.h> 
#include <linux/fs.h>  
#include <linux/kernel.h> /* for sprintf() */  
#include <linux/printk.h> 
#include <linux/types.h> 
#include <linux/uaccess.h> /* for get_user and put_user */ 
#include <linux/version.h>

#define BUF_LEN 80
#define DEVICE_NAME "chardev" /* Dev name as it appears in /proc/devices   */

enum { 
    CDEV_NOT_USED, 
    CDEV_EXCLUSIVE_OPEN, 
}; 
 
/* Is device open? Used to prevent multiple access to device */ 
static atomic_t already_open = ATOMIC_INIT(CDEV_NOT_USED); 
 
static char msg[BUF_LEN + 1]; /* The msg the device will give when asked */ 
 
static struct class *cls;

static int major; /* major number assigned to our device driver */ 

/*** chrdev include end ***/

static DEFINE_MUTEX(mu_lock); 
static DEFINE_MUTEX(rpmsg_lock);
static struct zynqmp_ipi_message *mb_msg;
static struct xlnx_rpmsg_mbox *zynqmp_rpmsg_mailbox;

enum xlnx_rpmsg_variants {
    XLNX6SX,
    XLNX7D,
    XLNX7ULP,
};
static enum xlnx_rpmsg_variants variant;

struct xlnx_virdev {
    struct virtio_device vdev;
    unsigned int vring[2];
    struct virtqueue *vq[2];
    int base_vq_id;
    int num_of_vqs;
    struct notifier_block nb;
};

struct xlnx_rpmsg_vproc {
    char *rproc_name;
    struct mutex lock;
    int vdev_nums;
#define MAX_VDEV_NUMS	7
    struct xlnx_virdev ivdev[MAX_VDEV_NUMS];
};

struct imx_mu_rpmsg_box {
	const char *name;
	struct blocking_notifier_head notifier;
};

static struct imx_mu_rpmsg_box mu_rpmsg_box = {
	.name	= "m4",
};

/* IPI buffer MAX length */
#define IPI_BUF_LEN_MAX	32U
/* RX mailbox client buffer max length */
#define RX_MBOX_CLIENT_BUF_MAX	(IPI_BUF_LEN_MAX + \
				 sizeof(struct zynqmp_ipi_message))

struct xlnx_rpmsg_mbox {
	unsigned char rx_mc_buf[RX_MBOX_CLIENT_BUF_MAX];
	struct mbox_client tx_mc;
	struct mbox_client rx_mc;
	struct work_struct mbox_work;
	struct device *dev;
	struct mbox_chan *tx_chan;
	struct mbox_chan *rx_chan;
};

#define MAX_NUM 10	/* enlarge it if overflow happen */

static void __iomem *mu_base;
static u32 m4_message[MAX_NUM];
static u32 in_idx, out_idx;
static DEFINE_MUTEX(mu_mutex);
static struct delayed_work rpmsg_work;
struct virtio_device *vdev_isr = NULL;

static __u64  reg_base;
volatile struct mailbox_set_register *mbox_reg_rpmsg;
volatile unsigned long *mailbox_context_rpmsg; // mailbox buffer context is 64 Bytess

/*
* For now, allocate 256 buffers of 512 bytes for each side. each buffer
* will then have 16B for the msg header and 496B for the payload.
* This will require a total space of 256KB for the buffers themselves, and
* 3 pages for every vring (the size of the vring depends on the number of
* buffers it supports).
*/
#define RPMSG_NUM_BUFS		(256)
#define RPMSG_BUF_SIZE		(512)

/*
* The alignment between the consumer and producer parts of the vring.
* Note: this is part of the "wire" protocol. If you change this, you need
* to update your BIOS image as well
*/
#define RPMSG_VRING_ALIGN	(4096)

/* With 256 buffers, our vring will occupy 3 pages */
#define RPMSG_RING_SIZE	((DIV_ROUND_UP(vring_size(RPMSG_NUM_BUFS, \
                RPMSG_VRING_ALIGN), PAGE_SIZE)) * PAGE_SIZE)

#define to_xlnx_virdev(vd) container_of(vd, struct xlnx_virdev, vdev)
#define to_xlnx_rpdev(vd, id) container_of(vd, struct xlnx_rpmsg_vproc, ivdev[id])

struct xlnx_rpmsg_vq_info {
    __u16 num;	/* number of entries in the virtio_ring */
    __u16 vq_id;	/* a globaly unique index of this virtqueue */
    __u16 simple_id;
    void *addr;	/* address where we mapped the virtio ring */
    struct xlnx_rpmsg_vproc *rpdev;
};

static u64 xlnx_rpmsg_get_features(struct virtio_device *vdev)
{
    /* VIRTIO_RPMSG_F_NS has been made private */
    return 1 << 0;
}

static int xlnx_rpmsg_finalize_features(struct virtio_device *vdev)
{
    /* Give virtio_ring a chance to accept features */
    vring_transport_features(vdev);
    return 0;
}

/**
 * handle_event_notified() - remoteproc notification work function
 * @work: pointer to the work structure
 *
 * It checks each registered remoteproc notify IDs.
 */
static void handle_event_notified(struct work_struct *work)
{
    // struct rproc *rproc;
    struct xlnx_rpmsg_mbox *z_rpmsg;

    z_rpmsg = container_of(work, struct xlnx_rpmsg_mbox, mbox_work);

    (void)mbox_send_message(z_rpmsg->rx_chan, NULL);
    // rproc = z_rproc->rproc;
    /*
    * We only use IPI for interrupt. The firmware side may or may
    * not write the notifyid when it trigger IPI.
    * And thus, we scan through all the registered notifyids.
    */
    // idr_for_each(&rproc->notifyids, event_notified_idr_cb, rproc);
}

/**
* xlnx_rpu_mb_rx_cb() - Receive channel mailbox callback
* @cl: mailbox client
* @msg: message pointer
*
* It will schedule the RPU notification work.
*/
static void xlnx_rpu_mb_rx_cb(struct mbox_client *cl, void *msg)
{
    // shedule bottom half.
    schedule_delayed_work(&rpmsg_work, 0);
}

static int xlnx_rpmsg_setup_mbox(struct xlnx_rpmsg_mbox *z_rpmsg,
    struct device_node *node)
{
    struct mbox_client *mclient;

    /* Setup TX mailbox channel client */
    mclient = &z_rpmsg->tx_mc;
    mclient->rx_callback = NULL;
    mclient->tx_block = false;
    mclient->knows_txdone = false;
    // mclient->tx_done = xlnx_rpu_mb_tx_done;
    mclient->dev = z_rpmsg->dev;

    /* Setup RX mailbox channel client */
    mclient = &z_rpmsg->rx_mc;
    mclient->dev = z_rpmsg->dev;
    mclient->rx_callback = xlnx_rpu_mb_rx_cb;
    mclient->tx_block = false;
    mclient->knows_txdone = false;
    mclient->tx_tout = 1234;

    INIT_WORK(&z_rpmsg->mbox_work, handle_event_notified);

    /* Request TX and RX channels */
    z_rpmsg->tx_chan = mbox_request_channel_byname(&z_rpmsg->tx_mc, "tx");
    if (IS_ERR(z_rpmsg->tx_chan)) {
        dev_err(z_rpmsg->dev, "failed to request mbox tx channel.\n");
        z_rpmsg->tx_chan = NULL;
        return -EINVAL;
    }

    z_rpmsg->rx_chan = mbox_request_channel_byname(&z_rpmsg->rx_mc, "rx");
    if (IS_ERR(z_rpmsg->rx_chan)) {
        dev_err(z_rpmsg->dev, "failed to request mbox rx channel.\n");
        z_rpmsg->rx_chan = NULL;
        return -EINVAL;
    }
    // skb_queue_head_init(&z_rproc->tx_mc_skbs);

    return 0;
}

/*!
* This function reads the status from status register.
*/
uint32_t MU_ReadStatus(void __iomem *base)
{
    return 0;
}

/*
* Wait and send message to the other core.
*/
void MU_SendMessage(void __iomem *base, uint32_t regIndex, uint32_t msg)
{

}


/*
* Wait to receive message from the other core.
*/
void MU_ReceiveMsg(void __iomem *base, uint32_t regIndex, uint32_t *msg)
{

}

/* line 290 */
/* kick the remote processor, and let it know which virtqueue to poke at */
static bool xlnx_rpmsg_notify(struct virtqueue *vq)
{
    mutex_lock(&mu_mutex); 

    int vqid = vq->index;
    mb_msg->len = sizeof(vqid);
    memcpy(mb_msg->data, &vqid, sizeof(vqid));
    mbox_send_message(zynqmp_rpmsg_mailbox->tx_chan, mb_msg);

    mutex_unlock(&mu_mutex); 
        
    return true;
}

static int xlnx_mu_rpmsg_callback(struct notifier_block *this,
                    unsigned long index, void *data)
{
    u32 mu_msg = (phys_addr_t) data;
    struct xlnx_virdev *virdev;

    virdev = container_of(this, struct xlnx_virdev, nb);

    pr_debug("%s mu_msg: 0x%x\n", __func__, mu_msg);
    /* ignore vq indices which are clearly not for us */
    mu_msg = mu_msg >> 16;
    if (mu_msg < virdev->base_vq_id || mu_msg > virdev->base_vq_id + 1) {
        pr_debug("mu_msg: 0x%x is invalid\n", mu_msg);
        return NOTIFY_DONE;
    }

    mu_msg -= virdev->base_vq_id;

    /*
    * Currently both PENDING_MSG and explicit-virtqueue-index
    * messaging are supported.
    * Whatever approach is taken, at this point 'mu_msg' contains
    * the index of the vring which was just triggered.
    */
    if (mu_msg < virdev->num_of_vqs)
        vring_interrupt(mu_msg, virdev->vq[mu_msg]);

    return NOTIFY_DONE;
}

int xlnx_mu_rpmsg_register_nb(const char *name, struct notifier_block *nb)
{
    if ((name == NULL) || (nb == NULL))
        return -EINVAL;

    if (!strcmp(mu_rpmsg_box.name, name))
        blocking_notifier_chain_register(&(mu_rpmsg_box.notifier), nb);
    else
        return -ENOENT;

    return 0;
}

int xlnx_mu_rpmsg_unregister_nb(const char *name, struct notifier_block *nb)
{
    if ((name == NULL) || (nb == NULL))
        return -EINVAL;

    if (!strcmp(mu_rpmsg_box.name, name))
        blocking_notifier_chain_unregister(&(mu_rpmsg_box.notifier),
                nb);
    else
        return -ENOENT;

    return 0;
}

static struct virtqueue *rp_find_vq(struct virtio_device *vdev,
                    unsigned int index,
                    void (*callback)(struct virtqueue *vq),
                    const char *name)
{
    struct xlnx_virdev *virdev = to_xlnx_virdev(vdev);
    struct xlnx_rpmsg_vproc *rpdev = to_xlnx_rpdev(virdev,
                            virdev->base_vq_id / 2);
    struct xlnx_rpmsg_vq_info *rpvq;
    struct virtqueue *vq;
    int err;

    rpvq = kmalloc(sizeof(*rpvq), GFP_KERNEL);
    if (!rpvq) {
        pr_info("rpmsg_char 278\n");
        return ERR_PTR(-ENOMEM);
    }
        

    /* ioremap'ing normal memory, so we cast away sparse's complaints */
    //rpvq->addr = (__force void *) ioremap_nocache(virdev->vring[index],
    // 						RPMSG_RING_SIZE);
    rpvq->addr = (__force void *) ioremap(virdev->vring[index],
                            RPMSG_RING_SIZE);

    if (!rpvq->addr) {
        err = -ENOMEM;
        pr_info("rpmsg_char 285\n");
        goto free_rpvq;
    }

    // memset(rpvq->addr, 0, RPMSG_RING_SIZE);
    
    pr_info("vring%d: phys 0x%x, virt 0x%x\n", index, virdev->vring[index],
                    rpvq->addr);

    vq = vring_new_virtqueue(index, RPMSG_NUM_BUFS, RPMSG_VRING_ALIGN,
            vdev, true, true, rpvq->addr, xlnx_rpmsg_notify, callback,
            name);
    if (!vq) {
        pr_info("vring_new_virtqueue failed\n");
        err = -ENOMEM;
        goto unmap_vring;
    }

    virdev->vq[index] = vq;
    vq->priv = rpvq;
    /* system-wide unique id for this virtqueue */
    rpvq->vq_id = virdev->base_vq_id + index;
    rpvq->rpdev = rpdev;
    rpvq->simple_id = index;
    mutex_init(&rpdev->lock);

    pr_info("rpmsg_char 309\n");

    return vq;

unmap_vring:
    /* iounmap normal memory, so make sparse happy */
    iounmap((__force void __iomem *) rpvq->addr);
    pr_info("rpmsg_char 316\n");
free_rpvq:
    kfree(rpvq);
    pr_info("rpmsg_char 319\n");
    return ERR_PTR(err);
}

static void xlnx_rpmsg_del_vqs(struct virtio_device *vdev)
{
    struct virtqueue *vq, *n;
    struct xlnx_virdev *virdev = to_xlnx_virdev(vdev);
    struct xlnx_rpmsg_vproc *rpdev = to_xlnx_rpdev(virdev,
                            virdev->base_vq_id / 2);

    list_for_each_entry_safe(vq, n, &vdev->vqs, list) {
        struct xlnx_rpmsg_vq_info *rpvq = vq->priv;

        iounmap(rpvq->addr);
        vring_del_virtqueue(vq);
        kfree(rpvq);
    }

    if (&virdev->nb)
        xlnx_mu_rpmsg_unregister_nb((const char *)rpdev->rproc_name,
                &virdev->nb);
}

// rpmsg_probe -> virtio_find_vqs

// static int xlnx_rpmsg_find_vqs(struct virtio_device *vdev, unsigned int nvqs,
//             struct virtqueue *vqs[],
//             vq_callback_t *callbacks[],
//             const char * const names[])
static int xlnx_rpmsg_find_vqs(struct virtio_device *vdev, unsigned nvqs,
                struct virtqueue *vqs[], vq_callback_t *callbacks[],
                const char * const names[], const bool *ctx,
                struct irq_affinity *desc)
{
    struct xlnx_virdev *virdev = to_xlnx_virdev(vdev);
    struct xlnx_rpmsg_vproc *rpdev = to_xlnx_rpdev(virdev,
                            virdev->base_vq_id / 2);
    int i, err;

    /* we maintain two virtqueues per remote processor (for RX and TX) */
    if (nvqs != 2)
        return -EINVAL;

    for (i = 0; i < nvqs; ++i) {
        vqs[i] = rp_find_vq(vdev, i, callbacks[i], names[i]);
        if (IS_ERR(vqs[i])) {
            err = PTR_ERR(vqs[i]);
            goto error;
        }
    }
    pr_info("rpmsg_char 373\n");
    virdev->num_of_vqs = nvqs;

    virdev->nb.notifier_call = xlnx_mu_rpmsg_callback;
    xlnx_mu_rpmsg_register_nb((const char *)rpdev->rproc_name, &virdev->nb);

    return 0;

error:
    pr_info("rpmsg_char 381\n");
    xlnx_rpmsg_del_vqs(vdev);
    return err;
}

static void xlnx_rpmsg_reset(struct virtio_device *vdev)
{
    dev_dbg(&vdev->dev, "reset !\n");
}

static u8 xlnx_rpmsg_get_status(struct virtio_device *vdev)
{
    return 0;
}

static void xlnx_rpmsg_set_status(struct virtio_device *vdev, u8 status)
{
    dev_dbg(&vdev->dev, "%s new status: %d\n", __func__, status);
}

static void xlnx_rpmsg_vproc_release(struct device *dev)
{
    /* this handler is provided so driver core doesn't yell at us */
}

static struct virtio_config_ops xlnx_rpmsg_config_ops = {
    .get_features	= xlnx_rpmsg_get_features,
    .finalize_features = xlnx_rpmsg_finalize_features,
    .find_vqs	= xlnx_rpmsg_find_vqs,
    .del_vqs	= xlnx_rpmsg_del_vqs,
    .reset		= xlnx_rpmsg_reset,
    .set_status	= xlnx_rpmsg_set_status,
    .get_status	= xlnx_rpmsg_get_status,
};

static struct xlnx_rpmsg_vproc xlnx_rpmsg_vprocs[] = {
    {
        .rproc_name	= "r5",
    },
};

static const struct of_device_id xlnx_rpmsg_dt_ids[] = {
    { .compatible = "fsl,xlnx6sx-rpmsg",  .data = (void *)XLNX6SX, },
    { .compatible = "fsl,xlnx7d-rpmsg",   .data = (void *)XLNX7D, },
    { .compatible = "fsl,xlnx7ulp-rpmsg", .data = (void *)XLNX7ULP, },
    { .compatible = "xilinx,zynqmp-rpmsg", .data = (void *)XLNX7ULP, },
    { /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, xlnx_rpmsg_dt_ids);

static int set_vring_phy_buf(struct platform_device *pdev,
            struct xlnx_rpmsg_vproc *rpdev, int vdev_nums)
{
    struct resource *res;
    resource_size_t size;
    unsigned int start, end;
    int i, ret = 0;

    res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
    if (res) {
        size = resource_size(res);
        start = res->start;
        end = res->start + size;
        for (i = 0; i < vdev_nums; i++) {
            rpdev->ivdev[i].vring[0] = start;
            rpdev->ivdev[i].vring[1] = start +
                        0x8000;
            start += 0x10000;
            if (start > end) {
                pr_err("Too small memory size %x!\n",
                        (u32)size);
                ret = -EINVAL;
                break;
            }
        }
    } else {
        return -ENOMEM;
    }

    return ret;
}

static int rtos_cmd_id = 0;

static void rpmsg_work_handler(struct work_struct *work)
{
    u32 message;
    unsigned long flags;

    // virtqueue callback
    struct xlnx_virdev *xlnx_virdev_inst = container_of(vdev_isr, struct xlnx_virdev, vdev);
    xlnx_virdev_inst->vq[rtos_cmd_id]->callback(xlnx_virdev_inst->vq[rtos_cmd_id]);

    // spin_lock_irqsave(&mu_lock, flags);
    // /* handle all incoming mu message */
    // while (in_idx != out_idx) {
    //     message = m4_message[out_idx % MAX_NUM];
    //     spin_unlock_irqrestore(&mu_lock, flags);

    //     blocking_notifier_call_chain(&(mu_rpmsg_box.notifier), 4,
    //                     (void *)(phys_addr_t)message);

    //     spin_lock_irqsave(&mu_lock, flags);
    //     m4_message[out_idx % MAX_NUM] = 0;
    //     out_idx++;
    // }
    // spin_unlock_irqrestore(&mu_lock, flags);
}

static int xlnx_rpmsg_probe(struct platform_device *pdev)
{
    pr_info("probe rpmsg device\n");
    int i, j, ret = 0;
    u32 irq;
    struct clk *clk;
    struct device_node *np_ipi;
    struct device *dev = &pdev->dev;
    struct device_node *np = pdev->dev.of_node;


    /* Initialize the mu unit used by rpmsg */
    // np_ipi = of_find_compatible_node(NULL, NULL, "xlnx,zynqmp-ipi-mailbox");
    // if (!np_ipi)
    //     pr_info("Cannot find MU-RPMSG entry in device tree\n");
    // ret = request_irq(irq, xlnx_ipi_rpmsg_isr,
    //     IRQF_EARLY_RESUME | IRQF_SHARED,
    //     "xlnx-ipi-rpmsg", dev);
    // if (ret) {
    //     pr_err("%s: register interrupt %d failed, rc %d\n",
    //         __func__, irq, ret);
    //     return ret;
    // }

    zynqmp_rpmsg_mailbox = devm_kzalloc(&pdev->dev, sizeof(struct xlnx_rpmsg_mbox), GFP_KERNEL);
    if (!zynqmp_rpmsg_mailbox)
        return -ENOMEM;
    zynqmp_rpmsg_mailbox->dev = &pdev->dev;

    ret = xlnx_rpmsg_setup_mbox(zynqmp_rpmsg_mailbox, NULL);
    if (ret) {
        pr_info("--------------- xlnx_rpmsg_probe 667 ---------------------\n");
        return ret;
    }
    
    mb_msg = kzalloc(sizeof(struct zynqmp_ipi_message), GFP_KERNEL);
    if (!mb_msg) {
        kfree (zynqmp_rpmsg_mailbox);
        return -ENOMEM;
    }

    struct resource *res;
    res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
    reg_base = (__u64)devm_ioremap(&pdev->dev, res->start,
        res->end - res->start);


    INIT_DELAYED_WORK(&rpmsg_work, rpmsg_work_handler);

    pr_info("MU is ready for cross core communication!\n");

    for (i = 0; i < ARRAY_SIZE(xlnx_rpmsg_vprocs); i++) {
        struct xlnx_rpmsg_vproc *rpdev = &xlnx_rpmsg_vprocs[i];

        ret = of_property_read_u32_index(np, "vdev-nums", i,
            &rpdev->vdev_nums);
        if (ret)
            rpdev->vdev_nums = 1;
        if (rpdev->vdev_nums > MAX_VDEV_NUMS) {
            pr_err("vdev-nums exceed the max %d\n", MAX_VDEV_NUMS);
            return -EINVAL;
        }

        if (!strcmp(rpdev->rproc_name, "r5")) {
            ret = set_vring_phy_buf(pdev, rpdev,
                        rpdev->vdev_nums);
            if (ret) {
                pr_err("No vring buffer.\n");
                return -ENOMEM;
            }
        } else {
            pr_err("No remote r5 processor.\n");
            return -ENODEV;
        }

        for (j = 0; j < rpdev->vdev_nums; j++) {
            pr_info("%s rpdev%d vdev%d: vring0 0x%x, vring1 0x%x\n",
                __func__, i, rpdev->vdev_nums,
                rpdev->ivdev[j].vring[0],
                rpdev->ivdev[j].vring[1]);
            rpdev->ivdev[j].vdev.id.device = VIRTIO_ID_RPMSG;
            rpdev->ivdev[j].vdev.config = &xlnx_rpmsg_config_ops;
            rpdev->ivdev[j].vdev.dev.parent = &pdev->dev;
            rpdev->ivdev[j].vdev.dev.release = xlnx_rpmsg_vproc_release;
            rpdev->ivdev[j].base_vq_id = j * 2;

            ret = register_virtio_device(&rpdev->ivdev[j].vdev);
            if (ret) {
                pr_err("%s failed to register rpdev: %d\n",
                        __func__, ret);
                return ret;
            }

            vdev_isr = &rpdev->ivdev[j].vdev;

        }
    }

    return ret;
}

static struct platform_driver xlnx_rpmsg_driver = {
    .driver = {
        .owner = THIS_MODULE,
        .name = "xlnx-rpmsg",
        .of_match_table = xlnx_rpmsg_dt_ids,
        },
    .probe = xlnx_rpmsg_probe,
};

/* Methods */ 
 
/* Called when a process tries to open the device file, like 
 * "sudo cat /dev/chardev" 
 */ 
static int device_open(struct inode *inode, struct file *file) 
{ 
    static int counter = 0; 

    if (atomic_cmpxchg(&already_open, CDEV_NOT_USED, CDEV_EXCLUSIVE_OPEN)) 
        return -EBUSY; 

    sprintf(msg, "I already told you %d times Hello world!\n", counter++); 
    try_module_get(THIS_MODULE); 

    return 0; 
} 

/* Called when a process closes the device file. */ 
static int device_release(struct inode *inode, struct file *file) 
{ 
    /* We're now ready for our next caller */ 
    atomic_set(&already_open, CDEV_NOT_USED); 

    /* Decrement the usage count, or else once you opened the file, you will 
    * never get rid of the module. 
    */ 
    module_put(THIS_MODULE); 

    return 0; 
} 

/* Called when a process, which already opened the dev file, attempts to 
* read from it. 
*/ 
static ssize_t device_read(struct file *filp, /* see include/linux/fs.h   */ 
                        char __user *buffer, /* buffer to fill with data */ 
                        size_t length, /* length of the buffer     */ 
                        loff_t *offset) 
{ 
    /* Number of bytes actually written to the buffer */ 
    int bytes_read = 0; 
    const char *msg_ptr = msg; 

    if (!*(msg_ptr + *offset)) { /* we are at the end of message */ 
        *offset = 0; /* reset the offset */ 
        return 0; /* signify end of file */ 
    } 

    msg_ptr += *offset; 

    /* Actually put the data into the buffer */ 
    while (length && *msg_ptr) { 
        /* The buffer is in the user data segment, not the kernel 
        * segment so "*" assignment won't work.  We have to use 
        * put_user which copies data from the kernel data segment to 
        * the user data segment. 
        */ 
        put_user(*(msg_ptr++), buffer++); 
        length--; 
        bytes_read++; 
    } 

    *offset += bytes_read; 

    /* Most read functions return the number of bytes put into the buffer. */ 
    return bytes_read; 
} 

/* Called when a process writes to dev file: echo "hi" > /dev/hello */ 
static ssize_t device_write(struct file *filp, const char __user *buff, 
                            size_t len, loff_t *off) 
{ 
    pr_alert("Sorry, this operation is not supported.\n"); 
    return -EINVAL; 
} 

static struct file_operations chardev_fops = { 
    .read = device_read, 
    .write = device_write, 
    .open = device_open, 
    .release = device_release, 
};

static int __init xlnx_rpmsg_init(void)
{
    int ret;
    pr_info("xlnx xlnx xlnx xlnx xlnx xlnx.\n");

    ret = platform_driver_register(&xlnx_rpmsg_driver);
    if (ret)
        pr_err("Unable to initialize rpmsg driver\n");
    else
        pr_info("xlnx rpmsg driver is registered.\n");

#if 0
    major = register_chrdev(0, DEVICE_NAME, &chardev_fops); 
 
    if (major < 0) { 
        pr_alert("Registering char device failed with %d\n", major); 
        return major; 
    } 
 
    pr_info("I was assigned major number %d.\n", major); 
 
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0) 
    cls = class_create(DEVICE_NAME); 
#else 
    cls = class_create(THIS_MODULE, DEVICE_NAME); 
#endif 
    device_create(cls, NULL, MKDEV(major, 0), NULL, DEVICE_NAME); 
 
    pr_info("Device created on /dev/%s\n", DEVICE_NAME); 
#endif

    return ret;
}

MODULE_AUTHOR("Freescale Semiconductor, Inc.");
MODULE_DESCRIPTION("iMX remote processor messaging virtio device");
MODULE_LICENSE("GPL v2");
late_initcall(xlnx_rpmsg_init);

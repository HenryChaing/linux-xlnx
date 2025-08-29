#include <linux/init.h>
#include <linux/module.h>
#include <linux/irqchip/arm-gic.h>
#include <linux/platform_device.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/list.h>
#include <linux/time.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/vmalloc.h>
#include <linux/of_reserved_mem.h>
#include <linux/interrupt.h>
#include <linux/slab.h>
#include <linux/delay.h>

// #include "rtos_cmdqu.h"
// #include "cvi_mailbox.h"
// #include "cvi_spinlock.h" 

#include <linux/of_address.h>
#include "npu_project_vm.h"

struct cvi_rtos_cmdqu_device {
	struct device *dev;
	struct miscdevice miscdev;
};

spinlock_t mailbox_queue_lock;
spinlock_t send_queue_lock;
static __u64  reg_base;
static int mailbox_irq;
static void* __iomem shared_mem_based_address; 
// static u32 hw_input[8] = {0x01e2fdf4, 0x0047018a, 0xff6effd5, 0xfdc9fc86, 0xfcddfc86, 0xfc9bfcc3, 0xfca8fc23, 0x01dc00bf};

static int cvi_rtos_cmdqu_open(struct inode *inode, struct file *file)
{
	return 0;
}

static int cvi_rtos_cmdqu_release(struct inode *inode, struct file *file)
{
	return 0;
}

struct rtos_cmdqu_wait_list_t {
	struct list_head list;
	cmdqu_t cmdq;
	wait_queue_head_t wq;
	int condition;
};

static struct rtos_cmdqu_wait_list_t rtos_cmdqu_wait_head;

/* used for callback test*/
static void callback_rtos_irq_handler(int cmd_id, unsigned int ptr, void *dev_id)
{
	// pr_info("callback_rtos_hander cmd_id = %x ptr=%x dev_id=%p\n", cmd_id, ptr, dev_id);
}

irqreturn_t rtos_irq_handler(int irq, void *dev_id)
{
	return IRQ_HANDLED;
}

long rtos_cmdqu_init(void)
{
	long ret = 0;

	// pr_info("RTOS_CMDQU_INIT\n");
	newip_regs = (struct newip_register *) reg_base;
	// pr_info("newip_regs=%p\n", newip_regs);

	return ret;
}

long rtos_cmdqu_deinit(void)
{
	long ret = 0;
	// pr_info("RTOS_CMDQU_DEINIT\n");
	//mailbox deinit
	return ret;
}

/*	
 *	Set INPUTSTREAM and OUTPUTSTREAM 
 *	Input 64 bits address write to two registers
 */ 
int newip_set_data_value(cmdqu_t *cmdq)
{
	int ret = 0;

	struct stream_address input_stream_address;
	struct stream_address output_stream_address;


	//TODO: Set Input Stream Addr.
	writel((unsigned int)(cmdq->input_stream_address >> 32 ), & newip_regs->newip_data_register.input_stream.upper);
	writel((unsigned int)( cmdq->input_stream_address & 0xffffffff ), & newip_regs->newip_data_register.input_stream.lower);

	// pr_info ("(input_stream_address, shared_mem_based_address) : (%x, %x)",cmdq->input_stream_address ,shared_mem_based_address);
    return ret;
}
EXPORT_SYMBOL(newip_set_data_value);


/*	
 *	Set INPUTSTREAM and OUTPUTSTREAM 
 *	Input 64 bits address write to two registers
 */ 
int newip_get_data_value(cmdqu_t *cmdq)
{
	int ret = 0;

	//TODO: Get Input Stream Addr.
	cmdq->input_stream_address = (unsigned long)(( readl(&newip_regs->newip_data_register.input_stream.upper) << 32 ) | readl(&newip_regs->newip_data_register.input_stream.lower));

	// pr_info ("(input_stream_address, shared_mem_based_address) : (%x, %x)",cmdq->input_stream_address ,shared_mem_based_address);

    return ret;
}
EXPORT_SYMBOL(newip_get_data_value);


/*	
 *	Read ap_ctrl_regs to know IP status 
 *	To get ap_done , ap_ready ...
 */ 
int newip_get_control_value(cmdqu_t *cmdq)
{
    int ret = 0;
	cmdq->cmd_id = readl(&newip_regs->newip_control_register.ap_ctrl_regs_offset.ap_ctrl_regs);
    return ret;
}
EXPORT_SYMBOL(newip_get_control_value);

/*	
 *	Write ap_ctrl_regs to change IP status 
 *	To get ap_done , ap_ready ...
 */ 
int newip_set_control_value(cmdqu_t *cmdq)
{
    int ret = 0;
	writel(cmdq->cmd_id, & newip_regs->newip_control_register.ap_ctrl_regs_offset.ap_ctrl_regs);
	return ret;
}
EXPORT_SYMBOL(newip_set_control_value);

// Print the value from Shared memory
int newip_get_shmem_value(struct ioctl_arg* array_pt)
{
    int ret = 0;
	for (int i = 0; i < 4; i++) {
		// pr_info("newip_regs + 4*%d : %x\n", i, readl(newip_regs + 4*i) );
	}
	for (int i = 0; i < 3; i++) {
		// pr_info("shared_mem_based_address + 4*%d : %x\n", i, readl(shared_mem_based_address + 4*i ) );
	}
	for (int i = 0; i < 3; i++) {
		// pr_info("shared_mem_based_address + 0x100 + 4*%d : %x\n", i, readl(shared_mem_based_address + 4*i + 0x100) );
	}
	
	for (int i = 0; i < 16; i++) {
		// array_pt->npu_array[i] = readw(shared_mem_based_address + 2*i + 0x100);
		array_pt->npu_array[i] = readw(shared_mem_based_address + 2*i);
	}

	return ret;
}
EXPORT_SYMBOL(newip_get_shmem_value);

// Print the value from Shared memory
int newip_set_shmem_value(struct ioctl_arg* array_pt)
{
    int ret = 0;
	
	for (int i = 0; i < 16; i++) {
		writew(array_pt->npu_array[i], shared_mem_based_address + 2*i);
	}
	for (int i = 0; i < 4; i++) {
		// pr_info("newip_regs + 4*%d : %x\n", i, readl(newip_regs + 4*i) );
	}
	for (int i = 0; i < 3; i++) {
		// pr_info("shared_mem_based_address + 4*%d : %x\n", i, readl(shared_mem_based_address + 4*i ) );
	}
	for (int i = 0; i < 3; i++) {
		// pr_info("shared_mem_based_address + 0x100 + 4*%d : %x\n", i, readl(shared_mem_based_address + 4*i + 0x100) );
	}

	return ret;
}
EXPORT_SYMBOL(newip_set_shmem_value);

static long cvi_rtos_cmdqu_ioctl(struct file *filp, unsigned int cmd, unsigned long  arg)
{
	struct cvi_rtos_cmdqu_device *dev = filp->private_data;
	struct rtos_cmdqu_wait_list_t *wait_list;
	struct list_head *pos;
	long ret = 0;
	unsigned long flags;
	struct ioctl_arg array;
	cmdqu_t cmdq;

	// // pr_info("%s dev=%p\n", __func__, dev);
	switch (cmd) {
		case RTOS_NPU_SET_DATA_VALUE:
			// pr_info("NPU_SET_DATA_VALUE\n");
			copy_from_user(&cmdq,
				(struct cmdqu_t __user *)arg,
				sizeof(struct cmdqu_t));
			ret = newip_set_data_value(&cmdq);
			break;
		case RTOS_NPU_GET_DATA_VALUE:
			// pr_info("NPU_GET_DATA_VALUE\n");
			ret = newip_get_data_value(&cmdq);
			ret += copy_to_user((struct cmdqu_t __user *)arg,
					&cmdq,
					sizeof(struct cmdqu_t));
			ret = 0;
			break;
		case RTOS_NPU_SET_CTRL_VALUE:
			// pr_info("NPU_SET_CTRL_VALUE\n");
			copy_from_user(&cmdq,
				(struct cmdqu_t __user *)arg,
				sizeof(struct cmdqu_t));
			ret = newip_set_control_value(&cmdq);
			break;
		case RTOS_NPU_GET_CTRL_VALUE:
			// pr_info("NPU_GET_CTRL_VALUE\n");
			ret = newip_get_control_value(&cmdq);
			while (!(cmdq.cmd_id & 0b110)) {
				ret = newip_get_control_value(&cmdq);
			}
			ret += copy_to_user((struct cmdqu_t __user *)arg,
					&cmdq,
					sizeof(struct cmdqu_t));
			break;
		case RTOS_NPU_SET_SHMEM_VALUE:
			// pr_info("NPU_SET_SHMEM_VALUE\n");
			copy_from_user(&array,
				(struct ioctl_arg __user *)arg,
				sizeof(struct ioctl_arg));
			ret = newip_set_shmem_value(&array);
			break;
		case RTOS_NPU_GET_SHMEM_VALUE:
			// pr_info("NPU_GET_SHMEM_VALUE\n");
			ret = newip_get_shmem_value(&array);
			ret += copy_to_user((struct ioctl_arg __user *)arg,
					&array,
					sizeof(struct ioctl_arg));
			break;				
		default:
			// pr_info("default\n");
			ret = -EFAULT;
			break;
	}
	return ret;
}

static const struct file_operations rtos_cmdqu_fops = {
	.owner = THIS_MODULE,
	.open = cvi_rtos_cmdqu_open,
	.release = cvi_rtos_cmdqu_release,
	.unlocked_ioctl = cvi_rtos_cmdqu_ioctl,
};

static int _register_dev(struct cvi_rtos_cmdqu_device *ndev)
{
	int rc;

	ndev->miscdev.minor = MISC_DYNAMIC_MINOR;
	ndev->miscdev.name = RTOS_CMDQU_DEV_NAME;
	ndev->miscdev.fops = &rtos_cmdqu_fops;

	rc = misc_register(&ndev->miscdev);
	if (rc) {
		dev_err(ndev->dev, "cvi_rtos_cmdqu: failed to register misc device.\n");
		return rc;
	}

	return 0;
}


static int set_stream_phy_buf(struct platform_device *pdev, cmdqu_t* cmdq)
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
		cmdq->input_stream_address = start;
		cmdq->output_stream_address = start + 0x8000;
		start += 0x10000;
		if (start > end) {
			pr_err("Too small memory size %x!\n",
					(u32)size);
			ret = -EINVAL;
		}
	} else {
		return -ENOMEM;
	}

	return ret;
}

static int cvi_rtos_cmdqu_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct cvi_rtos_cmdqu_device *ndev;
	struct device_node *np_mu;
	struct resource *res;
	int ret = 0;
	int err = -1;

	// pr_info("%s start ---\n", __func__);
	// pr_info("name=%s\n", pdev->name);
	ndev = devm_kzalloc(&pdev->dev, sizeof(*ndev), GFP_KERNEL);
	if (!ndev)
		return -ENOMEM;

	ndev->dev = dev;

	ret = _register_dev(ndev);
	if (ret < 0) {
		pr_err("regsiter cvi_rtos_cmdqu chrdev error\n");
		return ret;
	}
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);

	// void *address = vmalloc(sizeof(u32)*10000);
	// int *pointer = address;
	// *pointer = 32;
	// *(pointer + 4) = 64;


	reg_base = (__u64)devm_ioremap(&pdev->dev, res->start,
		res->end - res->start);

	// pr_info("res-reg: start: 0x%llx, end: 0x%llx, virt-addr(%llx).\n",
		// res->start, res->end, le64_to_cpu(reg_base));

	mailbox_irq = platform_get_irq_byname(pdev, "interrupt");

	INIT_LIST_HEAD(&rtos_cmdqu_wait_head.list);
	/* init cmdqu*/
	rtos_cmdqu_init();
	platform_set_drvdata(pdev, ndev);

	err = request_irq(mailbox_irq, rtos_irq_handler, 0, "NPU",
		(void *)ndev);

	if (err) {
		pr_err("fail to register interrupt handler\n");
		return -1;
	}

	/* Init memory to IP stream data*/
	cmdqu_t cmdq;
	set_stream_phy_buf(pdev, &cmdq);
	newip_set_data_value(&cmdq);

	np_mu = of_find_compatible_node(NULL, NULL, "xil,npu_mem");
	if (!np_mu) {
		// pr_info("did not find device node\n");
	}
	shared_mem_based_address = of_iomap(np_mu, 0);
	WARN_ON(!shared_mem_based_address);
	// pr_info("%s DONE\n", __func__);
	return 0;

}

static int cvi_rtos_cmdqu_remove(struct platform_device *pdev)
{
	struct cvi_rtos_cmdqu_device *ndev = platform_get_drvdata(pdev);

	misc_deregister(&ndev->miscdev);
	platform_set_drvdata(pdev, NULL);
	/* remove irq handler*/
	free_irq(mailbox_irq, ndev);
	rtos_cmdqu_deinit();
	// pr_info("%s DONE\n", __func__);

	return 0;
}

static const struct of_device_id cvi_rtos_cmdqu_match[] = {
	{ .compatible = "xlnx,design-new-ip-2-1.0" },
	{},
};

static struct platform_driver cvi_rtos_cmdqu_driver = {
	.probe = cvi_rtos_cmdqu_probe,
	.remove = cvi_rtos_cmdqu_remove,
	.driver = {
		.owner = THIS_MODULE,
		.name = RTOS_CMDQU_DEV_NAME,
		.of_match_table = cvi_rtos_cmdqu_match,
	},
};

struct class *pbase_class;
static void cvi_rtos_cmdqu_exit(void)
{
	platform_driver_unregister(&cvi_rtos_cmdqu_driver);
	class_destroy(pbase_class);
	// pr_info("%s DONE\n", __func__);
}

static int cvi_rtos_cmdqu_init(void)
{
	int rc;
	// pr_info("cvi_rtos_cmdqu_init\n");
	pbase_class = class_create(RTOS_CMDQU_DEV_NAME);
	if (IS_ERR(pbase_class)) {
		pr_err("create class failed\n");
		rc = PTR_ERR(pbase_class);
		goto cleanup;
	}

	platform_driver_register(&cvi_rtos_cmdqu_driver);
	// pr_info("%s done\n", __func__);
	return 0;
cleanup:
	cvi_rtos_cmdqu_exit();
	return rc;
}

MODULE_DESCRIPTION("RTOS_CMD_QUEUE");
MODULE_LICENSE("GPL");
module_init(cvi_rtos_cmdqu_init);
module_exit(cvi_rtos_cmdqu_exit);
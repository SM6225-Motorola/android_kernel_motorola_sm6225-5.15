// SPDX-License-Identifier: GPL-2.0-only
/*
 * msm-4.19 subsystem_restart userspace interface on top of remoteproc.
 *
 * The vendor partition of the Moto G32 was built for msm-4.19. There, the
 * peripheral manager (pm-service) finds the modem in
 * /sys/bus/msm_subsys/devices and powers it up by opening /dev/subsys_modem.
 * Nobody else boots it, and Wi-Fi and the RIL depend on the modem firmware.
 *
 * Only what that userspace reads is provided: name, state, restart_level and
 * the /dev/subsys_<name> nodes, which hold a remoteproc vote while open.
 */

#define pr_fmt(fmt) "msm_subsys: " fmt

#include <linux/device.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/remoteproc.h>
#include <linux/remoteproc/qcom_rproc.h>
#include <linux/slab.h>

struct msm_subsys {
	const char *name;
	const char *compatible;
	const char *ssr_name;

	struct device *dev;
	struct miscdevice misc;
	struct notifier_block nb;
	void *notifier;

	struct mutex lock;	/* protects rproc */
	struct rproc *rproc;
	bool online;
};

static struct msm_subsys subsystems[] = {
	{ "modem", "qcom,khaje-modem-pas", "mpss" },
	{ "adsp", "qcom,khaje-adsp-pas", "lpass" },
	{ "cdsp", "qcom,khaje-cdsp-pas", "cdsp" },
};

/* The remoteproc may register after this module: look it up on first use */
static struct rproc *msm_subsys_rproc(struct msm_subsys *subsys)
{
	struct device_node *np;

	mutex_lock(&subsys->lock);
	if (!subsys->rproc) {
		np = of_find_compatible_node(NULL, NULL, subsys->compatible);
		if (np && np->phandle)
			subsys->rproc = rproc_get_by_phandle(np->phandle);
		of_node_put(np);
	}
	mutex_unlock(&subsys->lock);

	return subsys->rproc;
}

static ssize_t name_show(struct device *dev, struct device_attribute *attr,
			 char *buf)
{
	struct msm_subsys *subsys = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%s\n", subsys->name);
}
static DEVICE_ATTR_RO(name);

static ssize_t state_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	struct msm_subsys *subsys = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%s\n",
			  READ_ONCE(subsys->online) ? "ONLINE" : "OFFLINE");
}
static DEVICE_ATTR_RO(state);

static ssize_t restart_level_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct rproc *rproc = msm_subsys_rproc(dev_get_drvdata(dev));

	if (!rproc)
		return -ENODEV;

	return sysfs_emit(buf, "%s\n",
			  rproc->recovery_disabled ? "SYSTEM" : "RELATED");
}

/* SYSTEM: a crash resets the SoC. RELATED: only the subsystem restarts. */
static ssize_t restart_level_store(struct device *dev,
				   struct device_attribute *attr,
				   const char *buf, size_t count)
{
	struct rproc *rproc = msm_subsys_rproc(dev_get_drvdata(dev));

	if (!rproc)
		return -ENODEV;

	if (sysfs_streq(buf, "RELATED"))
		rproc->recovery_disabled = false;
	else if (sysfs_streq(buf, "SYSTEM"))
		rproc->recovery_disabled = true;
	else
		return -EPERM;

	return count;
}
static DEVICE_ATTR_RW(restart_level);

static struct attribute *msm_subsys_attrs[] = {
	&dev_attr_name.attr,
	&dev_attr_state.attr,
	&dev_attr_restart_level.attr,
	NULL,
};
ATTRIBUTE_GROUPS(msm_subsys);

static struct bus_type msm_subsys_bus = {
	.name = "msm_subsys",
	.dev_groups = msm_subsys_groups,
};

static int msm_subsys_open(struct inode *inode, struct file *file)
{
	struct msm_subsys *subsys = container_of(file->private_data,
						 struct msm_subsys, misc);
	struct rproc *rproc = msm_subsys_rproc(subsys);
	int ret;

	if (!rproc)
		return -ENODEV;

	ret = rproc_boot(rproc);
	if (ret)
		pr_err("%s: boot failed: %d\n", subsys->name, ret);

	return ret;
}

static int msm_subsys_release(struct inode *inode, struct file *file)
{
	struct msm_subsys *subsys = container_of(file->private_data,
						 struct msm_subsys, misc);

	rproc_shutdown(subsys->rproc);
	return 0;
}

static const struct file_operations msm_subsys_fops = {
	.owner = THIS_MODULE,
	.open = msm_subsys_open,
	.release = msm_subsys_release,
	.llseek = noop_llseek,
};

static int msm_subsys_notify(struct notifier_block *nb, unsigned long event,
			     void *data)
{
	struct msm_subsys *subsys = container_of(nb, struct msm_subsys, nb);

	switch (event) {
	case QCOM_SSR_AFTER_POWERUP:
		WRITE_ONCE(subsys->online, true);
		break;
	case QCOM_SSR_BEFORE_SHUTDOWN:
		WRITE_ONCE(subsys->online, false);
		break;
	default:
		return NOTIFY_DONE;
	}

	sysfs_notify(&subsys->dev->kobj, NULL, "state");
	return NOTIFY_OK;
}

static void msm_subsys_dev_release(struct device *dev)
{
	kfree(dev);
}

static void msm_subsys_remove(struct msm_subsys *subsys)
{
	if (!subsys->dev)
		return;

	misc_deregister(&subsys->misc);
	qcom_unregister_ssr_notifier(subsys->notifier, &subsys->nb);
	device_unregister(subsys->dev);
	subsys->dev = NULL;
	if (subsys->rproc)
		rproc_put(subsys->rproc);
}

static int msm_subsys_add(struct msm_subsys *subsys, int id)
{
	struct device *dev;
	int ret;

	mutex_init(&subsys->lock);

	dev = kzalloc(sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;

	dev->bus = &msm_subsys_bus;
	dev->release = msm_subsys_dev_release;
	dev_set_drvdata(dev, subsys);
	ret = dev_set_name(dev, "subsys%d", id);
	if (!ret)
		ret = device_register(dev);
	if (ret) {
		put_device(dev);
		return ret;
	}
	subsys->dev = dev;

	subsys->nb.notifier_call = msm_subsys_notify;
	subsys->notifier = qcom_register_ssr_notifier(subsys->ssr_name,
						      &subsys->nb);
	if (IS_ERR(subsys->notifier)) {
		ret = PTR_ERR(subsys->notifier);
		goto err_dev;
	}

	subsys->misc.minor = MISC_DYNAMIC_MINOR;
	subsys->misc.fops = &msm_subsys_fops;
	subsys->misc.name = kasprintf(GFP_KERNEL, "subsys_%s", subsys->name);
	if (!subsys->misc.name) {
		ret = -ENOMEM;
		goto err_notifier;
	}

	ret = misc_register(&subsys->misc);
	if (ret)
		goto err_name;

	return 0;

err_name:
	kfree(subsys->misc.name);
err_notifier:
	qcom_unregister_ssr_notifier(subsys->notifier, &subsys->nb);
err_dev:
	device_unregister(dev);
	subsys->dev = NULL;
	return ret;
}

static int __init msm_subsys_init(void)
{
	int i, ret;

	ret = bus_register(&msm_subsys_bus);
	if (ret)
		return ret;

	for (i = 0; i < ARRAY_SIZE(subsystems); i++) {
		ret = msm_subsys_add(&subsystems[i], i);
		if (ret)
			goto err;
	}

	return 0;

err:
	while (i--) {
		msm_subsys_remove(&subsystems[i]);
		kfree(subsystems[i].misc.name);
	}
	bus_unregister(&msm_subsys_bus);
	return ret;
}
module_init(msm_subsys_init);

static void __exit msm_subsys_exit(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(subsystems); i++) {
		msm_subsys_remove(&subsystems[i]);
		kfree(subsystems[i].misc.name);
	}
	bus_unregister(&msm_subsys_bus);
}
module_exit(msm_subsys_exit);

MODULE_DESCRIPTION("msm-4.19 subsystem interface on top of remoteproc");
MODULE_LICENSE("GPL v2");
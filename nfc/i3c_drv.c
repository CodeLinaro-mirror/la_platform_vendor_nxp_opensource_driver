/******************************************************************************
 * Copyright (C) 2015, The Linux Foundation. All rights reserved.
 * Copyright 2019-2021,2023-2026 NXP
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 *
 ******************************************************************************/
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of_device.h>
#include <linux/interrupt.h>
#include <linux/delay.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <linux/of_gpio.h>
#include <linux/of_device.h>
#include "common.h"
#include "common_ese.h"

volatile bool is_probe_invoked;
/** @brief   This API used to write I3C data to I3C device.
 *
 *  @param dev   the dev structure for driver
 *  @param buf   the data to write
 *  @param count the number of bytes of data to be written.
 *  @param max_retry_count the number of retries for the write operation
 *
 *  @return ret  number of bytes written ,negative error core otherwise.
 */
static int i3c_write(struct nfc_dev *dev, const char *buf, const size_t count,
	      int max_retry_cnt)
{
	int ret = -EIO;
	int retry_count = 0;
	struct i3c_priv_xfer write_buf = { .rnw = NFC_I3C_WRITE,
					   .len = count,
					   .data.out = buf };
	do {
		ret = i3c_device_do_priv_xfers(
			dev->i3c_dev.device, &write_buf,
			(sizeof(write_buf) / sizeof(struct i3c_priv_xfer)));

		if (!ret) {
			ret = count;
			break;
		}
		pr_err("%s errno = %x ret = %d\n", __func__, write_buf.err, ret);
		retry_count++;

		usleep_range(WRITE_RETRY_WAIT_TIME_US,
			     (WRITE_RETRY_WAIT_TIME_US + 100));
	} while (retry_count < max_retry_cnt);
	return ret;
}

/** @brief   This API used to read data from I3C device.
 *
 *  @param dev   the dev structure for driver
 *  @param buf   the buffer to copy the data.
 *  @param count the number of bytes to be read.
 *  @param actual_len Actual number of bytes read length will be updated.
 *
 *  @return number of bytes read ,negative error code otherwise.
 */
static int i3c_read(struct nfc_dev *dev, char *buf, size_t count, int *actual_len)
{
	int ret = -EIO;
	struct i3c_priv_xfer read_buf = { .rnw = NFC_I3C_READ,
					  .len = count,
					  .actual_len = 0,
					  .data.in = buf };

	ret = i3c_device_do_priv_xfers(
		dev->i3c_dev.device, &read_buf,
		(sizeof(read_buf) / sizeof(struct i3c_priv_xfer)));
	*actual_len = read_buf.actual_len;
	if (!ret)
		ret = read_buf.actual_len;
	else
		pr_err("%s errno = %x ret=%d\n", __func__,
			read_buf.err, ret);

	return ret;
}

/** @brief   This API can be used to read I3C data.
 *
 *  This function is called from dev read API.
 *  @param dev  the dev structure for driver.
 *  @param buf   the buffer to copy the data.
 *  @param count the number of bytes to be read.
 *  @return number of bytes successfully read or error code in case of failure.
 */
static int nfc_i3c_data_read(struct nfc_dev *dev, char *buf, size_t count, int timeout)
{
	int ret = 0;
	u16 total_read_len = 0;
	u16 no_of_bytes_read = 0;
	unsigned char read_retry_count = 0;
	int actual_i3c_read_len = 0;
	struct i3c_dev *i3c_dev = &dev->i3c_dev;
	struct nfc_dev *nfc_dev =
		container_of(i3c_dev, struct nfc_dev, i3c_dev);

	if (!buf) {
		pr_err("%s: buf is not valid.\n", __func__);
		return -ENOMEM;
	}
	memset(buf, 0x00, count);

	if (timeout) {
		ret = wait_event_interruptible_timeout(
			nfc_dev->read_wq, nfc_dev->release_read,
			msecs_to_jiffies(timeout));
		if (ret < 0) {
			pr_err("nfc timeout for ibi interrupt is exceeded!! ret:%d\n",
			       ret);
			return ret;
		}
	} else {
		ret = wait_event_interruptible(nfc_dev->read_wq,
					       nfc_dev->release_read);
		if (ret) {
			pr_err("err wakeup of read pending!! ret %d\n", ret);
			return ret;
		}
	}
	nfc_dev->release_read = false;

	do {
		actual_i3c_read_len = 0;
		ret = i3c_read(nfc_dev, buf + no_of_bytes_read, MAX_I3C_READ_LENGTH,
						&actual_i3c_read_len);

		if (ret == -EAGAIN) {
			read_retry_count++;
			yield();
			usleep_range(NFC_READ_RETRY_WAIT_TIME_USEC, NFC_READ_RETRY_WAIT_TIME_USEC + 20);
		} else if (ret < 0) {
			pr_err("%s: i3c_read returned error %d\n", __func__, ret);
			return ret;
		} else { //Read success, clear retry counter
			if (read_retry_count)
				read_retry_count = 0x00;
		}

		no_of_bytes_read += actual_i3c_read_len;
		if (no_of_bytes_read  >= NCI_HDR_LEN && total_read_len == 0x00) {
			if (buf[0] == FW_MSG_CMD_RSP && buf[1] >= FW_MIN_PAYLOAD_LEN) {
				total_read_len =
					DL_HDR_LEN + buf[DL_PAYLOAD_LEN_IDX] + DL_CRC_LEN;
			} else
				total_read_len = NCI_HDR_LEN + buf[NCI_PAYLOAD_LEN_IDX];
		}
		if ((no_of_bytes_read > 0 && total_read_len == no_of_bytes_read) || total_read_len > MAX_NCI_BUFFER_SIZE)
			break;
	} while (read_retry_count <= MAX_I3C_READ_WRITE_RETRY_COUNT);
	if (read_retry_count > MAX_I3C_READ_WRITE_RETRY_COUNT)
		pr_err("%s: i3c_read ret %d, Max Retry reached %d\n", __func__, ret, read_retry_count);

	/* check if it's response of cold reset/protection command
	 * NFC HAL process shouldn't receive this data as
	 * command was sent by driver
	 */
	if (nfc_dev->cold_reset.rsp_pending) {
		if (IS_PROP_CMD_RSP(buf)) {
			wakeup_on_prop_rsp(nfc_dev, buf);
			/*
			 * NFC process doesn't know about cold reset command
			 * being sent as it was initiated by eSE process
			 * we shouldn't return any data to NFC process
			 */
			return 0;
		}
	}
	return total_read_len;
}

/** @brief   This API can be used to read data from I3C device from HAL layer.
 *
 *  This read function is registered during probe.
 *  When data is not available, it waits for required data to be present.
 *  @param filp  the device file handle opened by HAL.
 *  @param buf   the buffer to read the data.
 *  @param count the number of bytes to be read.
 *  @param offset the offset in the buf.
 *  @return Number of bytes read from I3C device ,error code for failures.
 */
static ssize_t nfc_i3c_dev_read(struct file *filp, char __user *buf, size_t count,
			 loff_t *offset)
{
	int ret;
	int actual_i3c_read_len = 0;
	struct nfc_dev *nfc_dev = filp->private_data;

	mutex_lock(&nfc_dev->read_mutex);
	if (count > MAX_NCI_BUFFER_SIZE)
		count = MAX_NCI_BUFFER_SIZE;
	if (nfc_dev->read_kbuf == NULL)
		return -ENOMEM;

	memset(nfc_dev->read_kbuf, 0x00, count);

	if (filp->f_flags & O_NONBLOCK) {
		ret = i3c_read(nfc_dev, nfc_dev->read_kbuf, count,
			&actual_i3c_read_len);
	} else
		ret = nfc_i3c_data_read(nfc_dev, nfc_dev->read_kbuf, count,
					0x00);

	if (ret <= 0) {
		pr_err("%s: buf read from I3C device returned error (%d)\n",
		       __func__, ret);
		ret = -EIO;
	} else if (copy_to_user(buf, nfc_dev->read_kbuf, ret)) {
		pr_warn("%s : failed to copy to user space\n", __func__);
		ret = -EFAULT;
	}

	mutex_unlock(&nfc_dev->read_mutex);
	return ret;
}

/** @brief   This API can be used to write data to I3C device.
 *
 *  @param filp  the device file handle opened by HAL.
 *  @param buf   the buffer to read the data.
 *  @param count the number of bytes to be read.
 *  @param offset the offset in the buf.

 *  @return ret count number of btes written, error code for failures.
 */
static ssize_t nfc_i3c_dev_write(struct file *filp, const char __user *buf,
			  size_t count, loff_t *offset)
{
	int ret;
	unsigned char write_retry_count = 0;
	struct nfc_dev *nfc_dev = filp->private_data;

	if (count > MAX_DL_BUFFER_SIZE) {
		pr_err("%s: requested writes size(%zu) more than expected\n",
		       __func__, count);
		return -ENOMEM;
	}

	if (copy_from_user(nfc_dev->write_kbuf, buf, count)) {
		pr_err("%s : failed to copy from user space\n", __func__);
		return -EFAULT;
	}

	do {
		ret = i3c_write(nfc_dev, nfc_dev->write_kbuf, count, NO_RETRY);
		if (ret != count) {
			if (ret == -EAGAIN) {
				write_retry_count++;
				yield();
				usleep_range(NFC_WRITE_RETRY_WAIT_TIME_USEC, NFC_WRITE_RETRY_WAIT_TIME_USEC + 20);
			} else {
				pr_err("%s: write err ret %d\n", __func__, ret);
				break;
			}
		} else {
			break;
		}
	} while (write_retry_count <= MAX_I3C_READ_WRITE_RETRY_COUNT);
	if (write_retry_count > MAX_I3C_READ_WRITE_RETRY_COUNT)
		pr_err("%s: i3c_write ret %d, Max Retry reached %d\n", __func__, ret, write_retry_count);

	pr_debug("%s : i3c-%d: NfcNciTx %x %x %x\n", __func__,
		 iminor(file_inode(filp)), nfc_dev->write_kbuf[0],
		 nfc_dev->write_kbuf[1], nfc_dev->write_kbuf[2]);
	return ret;
}

/** @brief   This API  is used to handle IBI coming from the I3C device.
 *  handler to read data from I3C device.
 *  @param device   I3C device.
 *  @param payload  payload shall be NULL for NFC device.
 *  @return void.
 */
static void i3c_ibi_handler(struct i3c_device *device,
			    const struct i3c_ibi_payload *payload)
{
	struct nfc_dev *nfc_dev = i3cdev_get_drvdata(device);
	struct i3c_dev *i3c_dev = &nfc_dev->i3c_dev;

	pr_debug("%s: Received read IBI request from slave", __func__);
	if (device_may_wakeup(&device->dev))
		pm_wakeup_event(&device->dev, WAKEUP_SRC_TIMEOUT);

	if (atomic_read(&i3c_dev->pm_state) == PM_STATE_NORMAL) {
		nfc_dev->release_read = true;
		wake_up(&nfc_dev->read_wq);
	} else {
		/*assume suspend state and expect only 1 IBI in suspend state */
		atomic_set(&i3c_dev->pm_state, PM_STATE_IBI_BEFORE_RESUME);
	}
}

/** @brief   This API can be used to enable IBI from the I3C device.
 *  @param nfc_dev  the dev structure for the slave
 *  @return 0 on success, error code for failures.
 */
static int i3c_enable_ibi(struct nfc_dev *dev)
{
	int ret = 0;
	int retry_count = 0;

	mutex_lock(&dev->i3c_dev.ibi_mutex);
	do {
		ret = i3c_device_enable_ibi(dev->i3c_dev.device);
		if (!ret) {
			pr_debug("%s: ibi enabled ret = %d", __func__, ret);
			break;
		}
		pr_info("en_ibi ret %d retrying..\n", ret);
		retry_count++;
		usleep_range(IBI_RETRY_WAIT_TIME_USEC,
			     (IBI_RETRY_WAIT_TIME_USEC + 100));
	} while (retry_count < RETRY_COUNT_IBI);
	mutex_unlock(&dev->i3c_dev.ibi_mutex);
	if (retry_count == RETRY_COUNT_IBI)
		pr_err("%s: retry exhausted", __func__);

	return ret;
}

/** @brief   This API can be used to disable IBI from the I3C device.
 *  @param nfc_dev  the dev structure for the slave
 *  @return 0 on success, error code for failures.
 */
static int i3c_disable_ibi(struct nfc_dev *dev)
{
	int ret = 0;
	int retry_count = 0;

	mutex_lock(&dev->i3c_dev.ibi_mutex);
	do {
		ret = i3c_device_disable_ibi(dev->i3c_dev.device);
		if (!ret) {
			pr_info("%s: ibi disabled\n", __func__);
			break;
		}
		pr_debug("dis_ibi ret %d retrying..\n", ret);
		retry_count++;
		usleep_range(IBI_RETRY_WAIT_TIME_USEC,
			     (IBI_RETRY_WAIT_TIME_USEC + 100));
	} while (retry_count < RETRY_COUNT_IBI);
	mutex_unlock(&dev->i3c_dev.ibi_mutex);
	if (retry_count == RETRY_COUNT_IBI)
		pr_err("%s: retry exhausted", __func__);

	return ret;
}

/** @brief   This API can be used to  request IBI from the I3C device.
 *  This function will request IBI from master controller for the device
 *  and register ibi handler, enable IBI .
 *  @param i3c_dev   the i3c_dev for the slave.
 *  @return 0 on success, error code for failures.
 */
static int i3c_request_ibi(struct i3c_dev *i3c_dev)
{
	int ret = 0;
	struct i3c_ibi_setup ibireq = {
		.handler = i3c_ibi_handler,
		.max_payload_len = MAX_IBI_PAYLOAD_LEN,
		.num_slots = NUM_NFC_IBI_SLOT,
	};
	ret = i3c_device_request_ibi(i3c_dev->device, &ibireq);
	pr_info("%s Request IBI status = %d\n", __func__, ret);
	return ret;
}

static const struct file_operations nfc_i3c_dev_fops = {
	.owner = THIS_MODULE,
	.read = nfc_i3c_dev_read,
	.write = nfc_i3c_dev_write,
	.open = nfc_dev_open,
	.flush = nfc_dev_flush,
	.release = nfc_dev_close,
	.unlocked_ioctl = nfc_dev_ioctl,
};

/** @brief   This API can be used to probe I3c device.
 *
 *  @param device   the i3c_dev for the slave.
 *  @return 0 on success, error code for failures.
 */
int nfc_i3c_dev_probe(struct i3c_device *device)
{
	int ret = 0;
	struct nfc_dev *nfc_dev = NULL;
	struct platform_configs nfc_configs;
	struct platform_gpio *nfc_gpio = &nfc_configs.gpio;

	is_probe_invoked = true;

	/*retrive details of gpios from dt */
	ret = nfc_parse_dt(&device->dev, &nfc_configs, PLATFORM_IF_I3C);
	if (ret) {
		pr_err("%s : failed to parse dt\n", __func__);
		return ret;
	}
	nfc_dev = kzalloc(sizeof(struct nfc_dev), GFP_KERNEL);
	if (nfc_dev == NULL) {
		pr_err("%s : failed to allocate memory\n", __func__);
		return -ENOMEM;
	}

	/*
	 * Memory allocation for the read from the I3C before
	 * storing it in Kbuf store
	 */
	nfc_dev->read_kbuf = kzalloc(MAX_NCI_BUFFER_SIZE, GFP_DMA | GFP_KERNEL);
	if (!nfc_dev->read_kbuf) {
		ret = -ENOMEM;
		goto err_free_read_kbuf;
	}
	nfc_dev->write_kbuf = kzalloc(MAX_DL_BUFFER_SIZE, GFP_DMA | GFP_KERNEL);
	if (!nfc_dev->write_kbuf) {
		ret = -ENOMEM;
		goto err_free_write_kbuf;
	}

	nfc_dev->nfc_state = NFC_STATE_NCI;
	nfc_dev->interface = PLATFORM_IF_I3C;
	nfc_dev->nfc_write = i3c_write;
	nfc_dev->nfc_read = nfc_i3c_data_read;
	nfc_dev->i3c_dev.device = device;

	ret = configure_gpio(nfc_gpio->ven, GPIO_OUTPUT_HIGH);
	if (ret) {
		pr_err("%s: unable to request nfc reset gpio [%d]\n", __func__,
		       nfc_gpio->ven);
		goto err;
	}
	/*copy the retrived gpio details from DT */
	memcpy(&nfc_dev->configs, &nfc_configs,
	       sizeof(struct platform_configs));

	/* init mutex and queues */
	init_waitqueue_head(&nfc_dev->read_wq);
	nfc_dev->release_read = false;
	mutex_init(&nfc_dev->i3c_dev.ibi_mutex);
	mutex_init(&nfc_dev->dev_ref_mutex);
	mutex_init(&nfc_dev->read_mutex);
	common_ese_init(nfc_dev);
	ret = nfc_misc_register(nfc_dev, &nfc_i3c_dev_fops, DEV_COUNT,
				NFC_I3C_CHAR_DEV_NAME, CLASS_NAME);
	if (ret) {
		pr_err("%s: nfc_misc_register failed\n", __func__);
		goto err_nfc_misc_unregister;
	}
	i3cdev_set_drvdata(device, nfc_dev);
	ret = i3c_request_ibi(&nfc_dev->i3c_dev);
	if (ret) {
		pr_err("%s: i3c_request_ibi failed\n", __func__);
		goto err_nfc_misc_unregister;
	}

	atomic_set(&nfc_dev->i3c_dev.pm_state, PM_STATE_NORMAL);
	device_init_wakeup(&device->dev, true);
	device_set_wakeup_capable(&device->dev, true);
	i3c_enable_ibi(nfc_dev);
	pr_info("%s probing nfc i3c successfully", __func__);
	return 0;

err_nfc_misc_unregister:
	nfc_misc_unregister(nfc_dev, DEV_COUNT);
	mutex_destroy(&nfc_dev->read_mutex);
	mutex_destroy(&nfc_dev->dev_ref_mutex);
	mutex_destroy(&nfc_dev->i3c_dev.ibi_mutex);
	common_ese_exit(nfc_dev);
err:
	gpio_free_all(nfc_dev);
err_free_write_kbuf:
	kfree(nfc_dev->write_kbuf);
err_free_read_kbuf:
	kfree(nfc_dev->read_kbuf);
	kfree(nfc_dev);
	pr_err("%s: probing not successful, check hardware\n", __func__);
	return ret;
}

/** @brief   This API is automatically called on shutdown or crash.
 *
 *  @param device   the i3c_dev for the slave.
 *  @return 0 on success, error code for failures.
 */
void nfc_i3c_dev_remove(struct i3c_device *device)
{
	struct nfc_dev *nfc_dev = i3cdev_get_drvdata(device);
	struct i3c_dev *i3c_dev = NULL;

	if (!nfc_dev) {
		pr_err("%s: device doesn't exist anymore\n", __func__);
		return;
	}

	if (nfc_dev->dev_ref_count > 0)
		pr_err("%s: device already in use\n", __func__);

	i3c_dev = &nfc_dev->i3c_dev;
	device_init_wakeup(&device->dev, false);
	i3c_disable_ibi(nfc_dev);
	i3c_device_free_ibi(device);

	nfc_misc_unregister(nfc_dev, DEV_COUNT);
	mutex_destroy(&nfc_dev->read_mutex);
	mutex_destroy(&nfc_dev->dev_ref_mutex);
	mutex_destroy(&i3c_dev->ibi_mutex);
	common_ese_exit(nfc_dev);

	gpio_free_all(nfc_dev);
	kfree(nfc_dev->read_kbuf);
	kfree(nfc_dev->write_kbuf);
	kfree(nfc_dev);
}

int nfc_i3c_dev_suspend(struct device *pdev)
{
	struct i3c_device *device = dev_to_i3cdev(pdev);
	struct nfc_dev *nfc_dev = i3cdev_get_drvdata(device);

	if (!nfc_dev) {
		pr_err("%s: device doesn't exist anymore\n", __func__);
		return -ENODEV;
	}

	if (device_may_wakeup(&device->dev))
		atomic_set(&nfc_dev->i3c_dev.pm_state, PM_STATE_SUSPEND);

	return 0;
}

int nfc_i3c_dev_resume(struct device *pdev)
{
	struct i3c_device *device = dev_to_i3cdev(pdev);
	struct nfc_dev *nfc_dev = i3cdev_get_drvdata(device);
	struct i3c_dev *i3c_dev = NULL;

	if (!nfc_dev) {
		pr_err("%s: device doesn't exist anymore\n", __func__);
		return -ENODEV;
	}
	i3c_dev = &nfc_dev->i3c_dev;
	if (device_may_wakeup(&device->dev))
		atomic_set(&i3c_dev->pm_state, PM_STATE_NORMAL);

	return 0;
}

static const struct i3c_device_id nfc_i3c_dev_id[] = {
	I3C_DEVICE(NFC_I3C_MANU_ID, NFC_I3C_PART_ID, 0),
	{},
};

static const struct of_device_id nfc_i3c_dev_match_table[] = {
	{ .compatible = NFC_I3C_DRV_STR },
	{}
};

static const struct dev_pm_ops nfc_i3c_dev_pm_ops = { SET_SYSTEM_SLEEP_PM_OPS(
	nfc_i3c_dev_suspend, nfc_i3c_dev_resume) };

static struct i3c_driver nfc_i3c_dev_driver = {
	.id_table = nfc_i3c_dev_id,
	.probe = nfc_i3c_dev_probe,
	.remove = nfc_i3c_dev_remove,
	.driver = {
		.owner = THIS_MODULE,
		.name = NFC_I3C_DRV_STR,
		.pm = &nfc_i3c_dev_pm_ops,
		.of_match_table = nfc_i3c_dev_match_table,
		.probe_type = PROBE_PREFER_ASYNCHRONOUS,
	},
};

MODULE_DEVICE_TABLE(of, nfc_i3c_dev_match_table);

static void ven_toggle(unsigned int ven_gpio, unsigned char retry_count)
{
	if (retry_count) {
		gpio_set_value(ven_gpio, 0);
		usleep_range(NFC_GPIO_SET_WAIT_TIME_US,
			     NFC_GPIO_SET_WAIT_TIME_US + 100);
	}
	gpio_set_value(ven_gpio, 1);
}

static int probe_observer_thread(void *arg)
{
	int ret = 0;
	unsigned char retry_count = 0;
	unsigned int ven_gpio = 0;
	struct device_node *nfc_np = NULL;
	DECLARE_WAIT_QUEUE_HEAD(observer_wq);

	pr_info("nfc gpio configuration during init");
	nfc_np = of_find_node_by_name(NULL, NFC_I3C_DT_NODE_STR);
	if (!nfc_np) {
		pr_err("finding nfc i3c slave node failed");
		return -ENODEV;
	}
	ven_gpio = of_get_named_gpio(nfc_np, DTS_VEN_GPIO_STR, 0);
	if ((!gpio_is_valid(ven_gpio))) {
		pr_err("invalid ven gpio %d from dt", ven_gpio);
		return -EINVAL;
	}
	do {
		ret = configure_gpio(ven_gpio, GPIO_OUTPUT);
		if (ret) {
			pr_err("%s: unable to request nfc reset gpio [%d]\n", __func__,
			ven_gpio);
			return -EINVAL;
		}
		ven_toggle(ven_gpio, retry_count);
		gpio_free(ven_gpio);
		if (wait_event_interruptible_timeout(observer_wq, is_probe_invoked, msecs_to_jiffies(PROBE_TIMEOUT_MSECS)) > 0) {
			pr_info("%s:nfc found", __func__);
			return 0;
		} else
			retry_count++;
	} while (retry_count < VEN_TOGGLE_RETRIALS);
	pr_err("%s: nfc_i3c_dev_probe never called after %u ven toggle retrials", __func__, retry_count);
	return -ENODEV;
}

static int __init nfc_dev_i3c_init(void)
{
	int ret = 0;
	static struct task_struct *ProbeObserverThread;

	pr_info("Loading NFC I3C driver\n");
	ret = i3c_driver_register_with_owner(&nfc_i3c_dev_driver, THIS_MODULE);
	if (ret != 0)
		pr_err("NFC I3C driver register error ret = %d", ret);

	ProbeObserverThread = kthread_create(probe_observer_thread, NULL, "Probe Observer Thread");
	if (ProbeObserverThread)
		wake_up_process(ProbeObserverThread);
	else
		pr_err("%s: Unable to ProbeObserverThread", __func__);

	return ret;
}

module_init(nfc_dev_i3c_init);

static void __exit nfc_i3c_dev_exit(void)
{
	pr_info("Unloading NXP NFC I3C driver\n");
	i3c_driver_unregister(&nfc_i3c_dev_driver);
}
module_exit(nfc_i3c_dev_exit);

MODULE_DESCRIPTION("NXP NFC I3C driver");
MODULE_LICENSE("GPL");

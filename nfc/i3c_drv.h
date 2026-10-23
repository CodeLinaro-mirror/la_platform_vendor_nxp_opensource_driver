/******************************************************************************
 * Copyright (C) 2015, The Linux Foundation. All rights reserved.
 * Copyright 2019-2021,2023-2025 NXP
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
#ifndef _I3C_DRV_H_
#define _I3C_DRV_H_

#define I3C_HOT_JOIN_ENABLED

#include <linux/i3c/master.h>
#include <linux/i3c/device.h>

//to to kept same as dt
#define NFC_I3C_DRV_STR "nxp,sn-nci"
#define NFC_I3C_MANU_ID (0x011B)
#define NFC_I3C_PART_ID (0x4DA1)

#define NFC_I3C_DT_NODE_STR "sn-i3c"

//Byte indicating I3C Read
#define NFC_I3C_READ 1

//Byte indicating I3C Write
#define NFC_I3C_WRITE 0

// Maximum no of IBI slot
#define NUM_NFC_IBI_SLOT 5

// Maximum  IBI payload length
#define MAX_IBI_PAYLOAD_LEN 1

// Time to wait before retrying for ibi enable or disable
#define IBI_RETRY_WAIT_TIME_USEC (2000)

//Time to wait before retrying for READ
#define NFC_READ_RETRY_WAIT_TIME_USEC (1000)

//Time to wait before retrying for WRITE
#define NFC_WRITE_RETRY_WAIT_TIME_USEC (1000)

// Retry count for enable/disable IBI CCC
#define RETRY_COUNT_IBI (4)

// NFC I3C character device name, this will be in /dev/
#define NFC_I3C_CHAR_DEV_NAME "nxp-nci-i3c"

#define MAX_I3C_READ_LENGTH (16)

#define MAX_I3C_READ_WRITE_RETRY_COUNT 10

#define PROBE_TIMEOUT_MSECS (1000)

#define VEN_TOGGLE_RETRIALS (3)

/**
 * struct i3c_dev   Structure representing device and driver data.
 * @i3c_device        Structure to represent I3C device.
 * @ibi_mutex:        allow disable/enable IBI during idle
 * @pm_state:         PM state of NFC I3C device.
 */
struct i3c_dev {
	struct i3c_device *device;
	struct mutex ibi_mutex;
	atomic_t pm_state;
};

int nfc_i3c_dev_probe(struct i3c_device *device);
void nfc_i3c_dev_remove(struct i3c_device *device);
int nfc_i3c_dev_suspend(struct device *device);
int nfc_i3c_dev_resume(struct device *device);
#endif //_I3C_DRV_H_

/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
/*
 * Copyright (c) 2021 Qualcomm Innovation Center, Inc. All rights reserved.
 * Copyright (c) 2020-2021, The Linux Foundation. All rights reserved.
 */

#ifndef __UAPI_LINUX_MSM_GENI_SERIAL_H
#define __UAPI_LINUX_MSM_GENI_SERIAL_H

/* IOCTLS used by BT clients to control UART power state */

#define MSM_GENI_SERIAL_TIOCFAULT	0x54EC  /* Uart fault */
#define MSM_GENI_SERIAL_TIOCPMGET	0x54ED	/* PM get */
#define MSM_GENI_SERIAL_TIOCPMPUT	0x54EE	/* PM put */
#define MSM_GENI_SERIAL_TIOCPMACT	0x54EF	/* PM is active */

/* Codes used by kernel 4.19 (TIOCPMGET/PUT/ACT), still used by its Bluetooth HAL */
#define MSM_GENI_SERIAL_TIOCPMGET_OLD	0x544D
#define MSM_GENI_SERIAL_TIOCPMPUT_OLD	0x544E
#define MSM_GENI_SERIAL_TIOCPMACT_OLD	0x544F

#endif /* __UAPI_LINUX_MSM_GENI_SERIAL_H */

/*
 * TinyUSB Configuration for USB Host HID (Keyboard)
 * Host on the native USB port, or on PIO-USB when CFG_TUH_RPI_PIO_USB=1,
 * or on both (FRANK_USB_HOST == 3, usb_hcd_router.c)
 *
 * With the host on the native port there is no USB CDC stdio (use the
 * UART); with it on PIO-USB the native port carries the CDC console.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

//--------------------------------------------------------------------
// COMMON CONFIGURATION
//--------------------------------------------------------------------

// MCU type
#ifndef CFG_TUSB_MCU
#define CFG_TUSB_MCU OPT_MCU_RP2040
#endif

// RHPort number used for host: 0 = native USB port, 1 = PIO-USB. With both
// ports as hosts (FRANK_USB_HOST == 3) it is PIO-USB's, the native one is 0.
#ifndef CFG_TUH_RPI_PIO_USB
#define CFG_TUH_RPI_PIO_USB 0
#endif
#ifndef BOARD_TUH_RHPORT
#define BOARD_TUH_RHPORT (CFG_TUH_RPI_PIO_USB ? 1 : 0)
#endif

// RHPort max speed: Full-Speed (12 Mbps)
#define BOARD_TUH_MAX_SPEED OPT_MODE_FULL_SPEED

// Host mode. With the host on PIO-USB (USB_CDC_CONSOLE), the native port
// is a device at the same time: the CDC console (usb_console.c).
#define CFG_TUH_ENABLED 1
/* TU_ASSERT counted (hid_app.c usbhid_tusb_assert_hook, the status line),
 * never a halt under a debugger */
#if FRANK_USB_HOST
#define CFG_TUSB_DEBUG_BREAKPOINT usbhid_tusb_assert_hook
#endif
#if USB_CDC_CONSOLE
#define CFG_TUD_ENABLED 1
#define BOARD_TUD_RHPORT 0
#define CFG_TUD_MAX_SPEED OPT_MODE_FULL_SPEED
#define CFG_TUD_ENDPOINT0_SIZE 64
#define CFG_TUD_CDC 1
#define CFG_TUD_CDC_RX_BUFSIZE 64
#define CFG_TUD_CDC_TX_BUFSIZE 64
#define CFG_TUD_CDC_EP_BUFSIZE 64
#define CFG_TUD_MSC 0
#define CFG_TUD_HID 0
#define CFG_TUD_MIDI 0
#define CFG_TUD_VENDOR 0
#else
#define CFG_TUD_ENABLED 0
#endif

// Default is max speed that hardware controller supports
#define CFG_TUH_MAX_SPEED BOARD_TUH_MAX_SPEED

//--------------------------------------------------------------------
// HOST CONFIGURATION
//--------------------------------------------------------------------

/*
 * Host limits, sized like pico-spec's on the same boards: there a keyboard
 * that frank-386 failed to enumerate worked on both ports. Composite
 * keyboards (boot + NKRO + media keys + vendor) can carry a configuration
 * descriptor over 256 bytes and need more HID slots; when a limit is hit
 * TinyUSB abandons enumeration and the keyboard just keeps resetting.
 */
// Size of buffer for control requests (the full configuration descriptor)
#define CFG_TUH_ENUMERATION_BUFSIZE 1024

// Host event queue; hub + composite device enumeration posts bursts
#define CFG_TUH_TASK_QUEUE_SZ 64

// Max number of devices (hub + devices behind it), and of hubs: one on each
// port with both ports as hosts
#if FRANK_USB_HOST == 3
#define CFG_TUH_DEVICE_MAX 8
#define CFG_TUH_HUB 2
#else
#define CFG_TUH_DEVICE_MAX 6
#define CFG_TUH_HUB 1
#endif

// Max number of HID interfaces (composite keyboards use several)
#define CFG_TUH_HID 8
/* frank-sdk: XInput pads (Xbox 360/One), frank-war2's driver (xinput_host.c) */
#define CFG_TUH_XINPUT 1

// Disable unused classes
#define CFG_TUH_CDC 0
#define CFG_TUH_VENDOR 0
/* Mass storage: off unless the firmware takes FRANK_USB_MSC (a USB stick as
 * FatFs volume 1, drivers/storage/usb_msc.c), which defines it 1 */
#ifndef CFG_TUH_MSC
#define CFG_TUH_MSC 0
#endif

//--------------------------------------------------------------------
// HID BUFFER SIZE
//--------------------------------------------------------------------

#define CFG_TUH_HID_EPIN_BUFSIZE 64
/* OUT: nothing sends output reports (a keyboard's LEDs would be 1 byte):
 * 16, not 64, x 8 interfaces of SRAM (frank-duke3d on AF ran out) */
#define CFG_TUH_HID_EPOUT_BUFSIZE 16

#ifdef __cplusplus
}
#endif

#endif /* TUSB_CONFIG_H */

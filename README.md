![uMTP-responder logo](https://raw.githubusercontent.com/viveris/uMTP-Responder/master/img/umtp-128h.png
)

# uMTP-Responder

## Lightweight USB Media Transfer Protocol (MTP) responder daemon for GNU/Linux

The uMTP-Responder allows files to be transferred to and from devices through the devices USB port.

### Main characteristics and features

- Implemented in C.

- Lightweight implementation.

- User space implementation.

- As few dependencies as possible.

- Hook to the FunctionFS/libcomposite or the GadgetFS Linux layer.

- Dynamic handles allocation (No file-system pre-scan).

- Unicode support.

- (Optional) Syslog support.

## Current status

### What is working

- Folder listing.

- Folder creation.

- Files & Folders upload.

- Files & Folders download.

- Files & Folders deletion.

- Files & Folders renaming.

- Files / folders changes async events.

- Up to 16 storage instances supported.

- Storages mount / unmount.

- Storages lock / unlock.

- Global and Storages GID/UID override options.

- GadgetFS and FunctionFS/libcomposite modes supported.

## Which platforms are supported ?

Any board with a USB device port should be compatible. The only requirement is to have the USB FunctionFS (CONFIG_USB_FUNCTIONFS) or GadgetFS (CONFIG_USB_GADGETFS) support enabled in your Linux kernel.
You also need to enable the board-specific USB device port driver (eg. dwc2 for the RaspberryPi Zero).

uMTP-Responder was tested on various Linux kernel versions (4.x.x / 5.x.x / 6.x.x ...) .
This may work with earlier kernels (v3.x.x and some v2.6.x versions) but without any guarantee.

### Successfully tested boards

- [Atmel Sama5D2 Xplained](https://www.microchip.com/en-us/development-tool/ATSAMA5D2C-XULT)

- [Raspberry PI Zero (W)](https://www.raspberrypi.com/products/raspberry-pi-zero-w/)

- [BeagleBone Black](https://www.beagleboard.org/boards/beaglebone-black)

- [Allwinner SoC based board](https://linux-sunxi.org/Table_of_Allwinner_based_boards).

- [NXP (Formerly Freescale) i.MX6 SabreSD](https://www.nxp.com/design/design-center/development-boards/i-mx-evaluation-and-development-boards/sabre-board-for-smart-devices-based-on-the-i-mx-6quad-applications-processors:RD-IMX6Q-SABRE). (Kernel v4.14)

- [Samsung Artik710 (Discontinued)](https://www.cnx-software.com/2019/03/14/samsung-artik-discontinued-iot-graveyard/) (FunctionFS mode)

- [Ultra96-V2](https://www.avnet.com/wps/portal/us/products/avnet-boards/avnet-board-families/ultra96-v2/) (Zynq UltraScale+, FunctionFS mode, SuperSpeed USB)

### Successfully tested client operating systems

- Windows 7, Windows 10, Windows 11, Linux, Android.

## How to build it ?

A simple "make" should be enough if you build uMTPrd directly on the target.

If you are using a cross-compile environment, set the "CC" variable to your GCC cross compiler.

You can also enable the syslog support with the C flag "USE_SYSLOG" and the verbose/debug output with the "DEBUG" C flag.

examples:

On a cross-compile environment :

```c
make CC=armv6j-hardfloat-linux-gnueabi-gcc
```

On a cross-compile environment with both syslog support and debug output options enabled :

```c
make CC=armv6j-hardfloat-linux-gnueabi-gcc USE_SYSLOG=1 DEBUG=1
```

Note: syslog support and debug output options can be enabled separately.

(replace "armv6j-hardfloat-linux-gnueabi-gcc" with your target gcc cross-compiler)

If you want to use it on a Kernel version < 3.15 you need to compile uMTPrd with old-style FunctionFS descriptors support :

```c
make CC=armv6j-hardfloat-linux-gnueabi-gcc OLD_FUNCTIONFS_DESCRIPTORS=1
```

To enable the systemd notify event support when the endpoint setup is done :

```c
make CC=armv6j-hardfloat-linux-gnueabi-gcc SYSTEMD=1
```

To get the current flags/options available :

```c
make help
```

## How to test it ?

```c
make test
```

This runs the umtprd binary on the build machine, without any USB hardware or root access : the FunctionFS end points are
replaced by local sockets, and a small MTP host written in Python sends the requests (Python 3.9 or later is needed, without any
additional module). It takes a few seconds, and is executed by GitHub at each push.

To run only some tests :

```c
make test TESTS="test_mtp.Files test_mtp.Events.test_file_changes"
```

These tests don't cover the USB drivers and the GadgetFS mode : a test on a real target is still needed for them.

## How to set it up ?

A config file should copied into the folder /etc/umtprd/umtprd.conf
This file defines the storage entries (host path and name), the MTP device name, the USB vendor & product IDs and the USB device configuration.
Check the file [umtprd.conf](conf/umtprd.conf) file for details on available options.

Optional drop-in files can be placed in `/etc/umtprd/umtprd.conf.d/*.conf` (the config file path followed by `.d`). They are read in alphabetical order after the main file and add to / override its settings.

## How to launch it ?

Once you have configured the correct settings in umtprd.conf, you can use umtprd_ffs.sh or umtprd_gfs.sh to launch it in FunctionFS/GadgetFS mode or use udev to launch the deamon when the usb device port is connected.

## Runtime operations

uMTP-Responder supports dynamic commands to add/mount/umount/remove storage and lock/unlock storage.

Examples:

Unlock all locked storage (set with the 'locked' option in the configuration file) :

```c
umtprd -cmd:unlock
```

Lock all lockable storage (set with the 'locked' option in the configuration file) :

```c
umtprd -cmd:lock
```

"addstorage"/"rmstorage" commands to dynamically add/remove storage :

```c
umtprd '-cmd:addstorage:/tmp Tmp rw'
```

```c
umtprd '-cmd:rmstorage:Tmp'
```

Use double-quotes when arguments have spaces in them:

```c
umtprd '-cmd:addstorage:/path "My Path" rw,removable'
```

```c
umtprd '-cmd:rmstorage:"My Path"'
```

"mount"/"unmount" commands to dynamically mount/unmount storage.

```c
umtprd '-cmd:mount:"Storage name"'
```

```c
umtprd '-cmd:unmount:"Storage name"'
```

## License

This project is licensed under the GNU General Public License version 3 - see the [LICENSE](LICENSE) file for details

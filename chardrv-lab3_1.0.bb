SUMMARY = "Lab3 chardrv: params + netlink + nmap + sysfs + seq_file"
DESCRIPTION = "${SUMMARY}"
LICENSE = "CLOSED"

inherit module

SRC_URI = "file://Makefile \
           file://chardrv_lab3.c \
           file://chardrv_netlink.c \
           file://chardrv_netlink.h"

S = "${WORKDIR}"
RPROVIDES:${PN} += "kernel-module-chardrv-lab3"


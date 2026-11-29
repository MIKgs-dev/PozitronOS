#ifndef KERNEL_INSTALLER_FS_H
#define KERNEL_INSTALLER_FS_H

#include "kernel/multiboot.h"

int installer_fs_load(multiboot_info_t* mb_info);

#endif
#ifndef KERNEL_INSTALLER_H
#define KERNEL_INSTALLER_H

#include "kernel/multiboot.h"

void installer_run(multiboot_info_t* mb_info);

#endif
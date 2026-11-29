#include "loader/elf.h"
#include "fs/vfs.h"
#include "kernel/memory.h"
#include "kernel/paging.h"
#include "drivers/serial.h"
#include "lib/string.h"
#include "kernel/task.h"
#include "kernel/notif.h"

extern page_directory_t* current_directory;

static page_directory_t* elf_create_user_directory(void) {
    page_directory_t* dir = (page_directory_t*)kmalloc_aligned(sizeof(page_directory_t), PAGE_SIZE);
    if (!dir) return NULL;
    
    memset(dir, 0, sizeof(page_directory_t));
    
    if (kernel_page_directory) {
        for (uint32_t i = 0; i < 1024; i++) {
            if (kernel_page_directory->entries[i]) {
                dir->entries[i] = kernel_page_directory->entries[i];
            }
        }
    } else {
        serial_puts("[ELF] ERROR: kernel_page_directory is NULL!\n");
        notif_error("ELF Loader", "Kernel page directory is NULL!");
    }
    
    return dir;
}

static int elf_map_phdr(page_directory_t* dir, Elf32_Phdr* phdr, struct vfs_file* f) {
    if (phdr->p_type != PT_LOAD) return 0;
    if (phdr->p_memsz == 0) return 0;
    
    int ret = 0;
    uint32_t old_cr3;
    uint32_t cr3_switched = 0;
    
    uint32_t start_vaddr = phdr->p_vaddr & ~(PAGE_SIZE - 1);
    uint32_t end_vaddr = (phdr->p_vaddr + phdr->p_memsz + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    
    for (uint32_t vaddr = start_vaddr; vaddr < end_vaddr; vaddr += PAGE_SIZE) {
        uint32_t phys = alloc_frame();
        if (!phys) { ret = -1; goto out; }
        memset((void*)phys, 0, PAGE_SIZE);
        
        uint32_t dir_idx = vaddr / PAGE_SIZE / 1024;
        uint32_t table_idx = (vaddr / PAGE_SIZE) % 1024;
        
        if (!(dir->entries[dir_idx] & PAGE_PRESENT)) {
            page_table_t* new_table = (page_table_t*)kmalloc_aligned(sizeof(page_table_t), PAGE_SIZE);
            if (!new_table) { free_frame(phys); ret = -1; goto out; }
            memset(new_table, 0, sizeof(page_table_t));
            dir->entries[dir_idx] = (uint32_t)new_table | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
        } else {
            // ПРИНУДИТЕЛЬНО ставим флаг USER, если PDE пришёл из ядра
            dir->entries[dir_idx] |= PAGE_USER | PAGE_WRITABLE;
        }
        
        page_table_t* table = (page_table_t*)(dir->entries[dir_idx] & 0xFFFFF000);
        table->entries[table_idx] = phys | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
        
        // СБРАСЫВАЕМ TLB для этого адреса
        asm volatile("invlpg (%0)" :: "r"(vaddr) : "memory");
    }
    
    asm volatile("mov %%cr3, %0" : "=r"(old_cr3));
    asm volatile("mov %0, %%cr3" : : "r"(dir));
    cr3_switched = 1;
    
    if (phdr->p_filesz > 0) {
        uint32_t bytes_read = 0;
        vfs_lseek(f, phdr->p_offset, 0);
        vfs_read(f, (void*)phdr->p_vaddr, phdr->p_filesz, &bytes_read);
    }
    
    if (phdr->p_memsz > phdr->p_filesz) {
        memset((void*)(phdr->p_vaddr + phdr->p_filesz), 0, 
               phdr->p_memsz - phdr->p_filesz);
    }
    
out:
    if (cr3_switched) {
        asm volatile("mov %0, %%cr3" : : "r"(old_cr3));
    }
    return ret;
}

static int elf_setup_stack(page_directory_t* dir) {
    uint32_t stack_top = 0x50000000;
    uint32_t stack_pages = 64;

    for (uint32_t i = 0; i < stack_pages; i++) {
        uint32_t vaddr = stack_top - (i + 1) * PAGE_SIZE;

        uint32_t phys = alloc_frame();
        if (!phys) return -1;
        memset((void*)phys, 0, PAGE_SIZE);

        uint32_t dir_idx = vaddr / PAGE_SIZE / 1024;
        uint32_t table_idx = (vaddr / PAGE_SIZE) % 1024;

        if (dir->entries[dir_idx] & PAGE_PRESENT) {
            page_table_t* existing = (page_table_t*)(dir->entries[dir_idx] & 0xFFFFF000);
            page_table_t* kernel_table = NULL;
            if (kernel_page_directory && (kernel_page_directory->entries[dir_idx] & PAGE_PRESENT)) {
                kernel_table = (page_table_t*)(kernel_page_directory->entries[dir_idx] & 0xFFFFF000);
            }
            if (existing == kernel_table) {
                page_table_t* new_table = (page_table_t*)kmalloc_aligned(sizeof(page_table_t), PAGE_SIZE);
                if (!new_table) { free_frame(phys); return -1; }
                memset(new_table, 0, sizeof(page_table_t));
                dir->entries[dir_idx] = (uint32_t)new_table | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
            } else {
                dir->entries[dir_idx] |= PAGE_USER | PAGE_WRITABLE;
            }
        } else {
            page_table_t* new_table = (page_table_t*)kmalloc_aligned(sizeof(page_table_t), PAGE_SIZE);
            if (!new_table) { free_frame(phys); return -1; }
            memset(new_table, 0, sizeof(page_table_t));
            dir->entries[dir_idx] = (uint32_t)new_table | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
        }

        page_table_t* table = (page_table_t*)(dir->entries[dir_idx] & 0xFFFFF000);
        table->entries[table_idx] = phys | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
        
        asm volatile("invlpg (%0)" :: "r"(vaddr) : "memory");
    }

    uint32_t old_cr3;
    asm volatile("mov %%cr3, %0" : "=r"(old_cr3));
    asm volatile("mov %0, %%cr3" : : "r"(dir));

    uint32_t* sp = (uint32_t*)0x4FFFFFFC;
    sp[0] = 0;

    asm volatile("mov %0, %%cr3" : : "r"(old_cr3));

    return 0;
}

static uint32_t elf_setup_stack_with_args(page_directory_t* dir, int argc, const char** argv) {
    uint32_t stack_top = 0x50000000;
    for (uint32_t i = 0; i < 64; i++) {
        uint32_t vaddr = stack_top - (i + 1) * PAGE_SIZE;
        uint32_t phys = alloc_frame();
        if (!phys) return 0;
        memset((void*)phys, 0, PAGE_SIZE);
        uint32_t dir_idx = vaddr / PAGE_SIZE / 1024;
        uint32_t table_idx = (vaddr / PAGE_SIZE) % 1024;
        if (dir->entries[dir_idx] & PAGE_PRESENT) {
            page_table_t* existing = (page_table_t*)(dir->entries[dir_idx] & 0xFFFFF000);
            page_table_t* kernel_table = NULL;
            if (kernel_page_directory && (kernel_page_directory->entries[dir_idx] & PAGE_PRESENT)) {
                kernel_table = (page_table_t*)(kernel_page_directory->entries[dir_idx] & 0xFFFFF000);
            }
            if (existing == kernel_table) {
                page_table_t* new_table = (page_table_t*)kmalloc_aligned(sizeof(page_table_t), PAGE_SIZE);
                if (!new_table) { free_frame(phys); return 0; }
                memset(new_table, 0, sizeof(page_table_t));
                dir->entries[dir_idx] = (uint32_t)new_table | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
            } else {
                dir->entries[dir_idx] |= PAGE_USER | PAGE_WRITABLE;
            }
        } else {
            page_table_t* new_table = (page_table_t*)kmalloc_aligned(sizeof(page_table_t), PAGE_SIZE);
            if (!new_table) { free_frame(phys); return 0; }
            memset(new_table, 0, sizeof(page_table_t));
            dir->entries[dir_idx] = (uint32_t)new_table | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
        }
        page_table_t* table = (page_table_t*)(dir->entries[dir_idx] & 0xFFFFF000);
        table->entries[table_idx] = phys | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
        
        asm volatile("invlpg (%0)" :: "r"(vaddr) : "memory");
    }
    uint32_t old_cr3;
    asm volatile("mov %%cr3, %0" : "=r"(old_cr3));
    asm volatile("mov %0, %%cr3" : : "r"(dir));
    uint32_t sp = stack_top;
    if (argc < 0) argc = 0;
    if (argc > 32) argc = 32;
    uint32_t arg_ptrs[32];
    for (int i = argc - 1; i >= 0; i--) {
        const char* arg = argv[i] ? argv[i] : "";
        int len = 0;
        while (arg[len]) len++;
        len++;   /* +NUL */
        sp -= len;
        sp &= ~3u;
        char* dst = (char*)sp;
        for (int j = 0; j < len; j++) {
            dst[j] = arg[j];
        }
        arg_ptrs[i] = sp;
    }
    sp -= 4;
    *(uint32_t*)sp = 0;
    for (int i = argc - 1; i >= 0; i--) {
        sp -= 4;
        *(uint32_t*)sp = arg_ptrs[i];
    }
    sp -= 4;
    *(uint32_t*)sp = (uint32_t)argc;
    asm volatile("mov %0, %%cr3" : : "r"(old_cr3));
    return sp;
}

int elf_load(const char* path) {
    struct vfs_file* f = NULL;
    page_directory_t* dir = NULL;
    int result = 0;
    
    int res = vfs_open(path, 0, &f); 
    if (res != 0 || !f) {
        serial_puts("[ELF] Failed to open file\n");
        notif_printf(NOTIF_ERROR, "ELF Loader", "Failed to open file: %s", path);
        return -1;
    }
    
    Elf32_Ehdr ehdr;
    uint32_t bytes = 0;
    vfs_read(f, &ehdr, sizeof(ehdr), &bytes);
    
    if (ehdr.e_ident[EI_MAG0] != ELFMAG0 || ehdr.e_ident[EI_MAG1] != ELFMAG1 ||
        ehdr.e_ident[EI_MAG2] != ELFMAG2 || ehdr.e_ident[EI_MAG3] != ELFMAG3) {
        serial_puts("[ELF] Invalid ELF magic\n");
        notif_printf(NOTIF_ERROR, "ELF Loader", "Invalid ELF magic format in %s", path);
        vfs_close(f);
        return -1;
    }
    
    uint32_t stack_top = 0x50000000;
    uint32_t stack_bottom = stack_top - (64 * PAGE_SIZE);
    uint32_t max_prog_addr = 0;
    
    vfs_lseek(f, ehdr.e_phoff, 0);
    for (int i = 0; i < ehdr.e_phnum; i++) {
        Elf32_Phdr phdr;
        uint32_t bytes_read = 0;
        vfs_read(f, &phdr, sizeof(phdr), &bytes_read);
        if (bytes_read != sizeof(phdr)) break;
        
        if (phdr.p_type == PT_LOAD) {
            uint32_t end = phdr.p_vaddr + phdr.p_memsz;
            if (end > max_prog_addr) max_prog_addr = end;
        }
    }
    
    if (stack_bottom < max_prog_addr) {
        serial_puts("[ELF] ERROR: Stack overlaps with program segments!\n");
        vfs_close(f);
        notif_error("ELF Loader", "Stack overlaps with program segments");
        return -1;
    }

    uint32_t brk_start = (max_prog_addr + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    uint32_t brk_max = stack_bottom;
    
    if (brk_start >= brk_max) {
        serial_puts("[ELF] ERROR: No room for brk!\n");
        vfs_close(f);
        notif_error("ELF Loader", "No room for program heap");
        return -1;
    }
    
    uint32_t eflags;
    asm volatile("pushf; pop %0" : "=r"(eflags));
    int interrupts_were_enabled = (eflags & 0x200) ? 1 : 0;
    
    asm volatile("cli");

    dir = elf_create_user_directory();
    if (!dir) {
        serial_puts("[ELF] Failed to create page directory\n");
        vfs_close(f);
        if (interrupts_were_enabled) asm volatile("sti");
        notif_error("ELF Loader", "Out of memory: target page directory failed");
        return -1;
    }
    
    uint32_t old_cr3;
    asm volatile("mov %%cr3, %0" : "=r"(old_cr3));
    asm volatile("mov %0, %%cr3" : : "r"(dir));
    
    vfs_lseek(f, ehdr.e_phoff, 0);
    for (int i = 0; i < ehdr.e_phnum; i++) {
        Elf32_Phdr phdr;
        uint32_t bytes_read = 0;
        vfs_read(f, &phdr, sizeof(phdr), &bytes_read);
        if (bytes_read != sizeof(phdr)) break;
        
        if (phdr.p_type == PT_LOAD) {
            if (elf_map_phdr(dir, &phdr, f) != 0) {
                serial_puts("[ELF] Failed to map segment\n");
                asm volatile("mov %0, %%cr3" : : "r"(old_cr3));
                vfs_close(f);
                if (interrupts_were_enabled) asm volatile("sti");
                notif_printf(NOTIF_ERROR, "ELF Loader", "Failed to map segment %d for %s", i, path);
                return -1;
            }
        }
    }
    
    vfs_close(f);
    
    if (elf_setup_stack(dir) != 0) {
        serial_puts("[ELF] Failed to setup stack\n");
        asm volatile("mov %0, %%cr3" : : "r"(old_cr3));
        if (interrupts_were_enabled) asm volatile("sti");
        notif_error("ELF Loader", "Failed to allocate user stack space");
        return -1;
    }
    
    asm volatile("mov %0, %%cr3" : : "r"(old_cr3));
    
    serial_puts("[ELF] Registering process in scheduler...\n");
    task_t* new_task = task_create((uint32_t)ehdr.e_entry, (uint32_t)dir, brk_start, brk_max, 0x4FFFFFFC);
    serial_puts("[ELF] Task successfully created for executable!\n");
    
    if (interrupts_were_enabled) asm volatile("sti");
    
    if (!new_task) {
        serial_puts("[ELF] Failed to create task\n");
        return -1;
    }
    
    return (int)new_task->id;
}

int elf_load_with_args(const char* path, int argc, const char** argv) {
    struct vfs_file* f = NULL;
    page_directory_t* dir = NULL;
    int result = 0;
    
    int res = vfs_open(path, 0, &f); 
    if (res != 0 || !f) {
        serial_puts("[ELF] Failed to open file\n");
        notif_printf(NOTIF_ERROR, "ELF Loader", "Failed to open file: %s", path);
        return -1;
    }
    
    Elf32_Ehdr ehdr;
    uint32_t bytes = 0;
    vfs_read(f, &ehdr, sizeof(ehdr), &bytes);
    
    if (ehdr.e_ident[EI_MAG0] != ELFMAG0 || ehdr.e_ident[EI_MAG1] != ELFMAG1 ||
        ehdr.e_ident[EI_MAG2] != ELFMAG2 || ehdr.e_ident[EI_MAG3] != ELFMAG3) {
        serial_puts("[ELF] Invalid ELF magic\n");
        notif_printf(NOTIF_ERROR, "ELF Loader", "Invalid ELF magic format in %s", path);
        vfs_close(f);
        return -1;
    }
    
    uint32_t stack_top = 0x50000000;
    uint32_t stack_bottom = stack_top - (64 * PAGE_SIZE);
    uint32_t max_prog_addr = 0;
    
    vfs_lseek(f, ehdr.e_phoff, 0);
    for (int i = 0; i < ehdr.e_phnum; i++) {
        Elf32_Phdr phdr;
        uint32_t bytes_read = 0;
        vfs_read(f, &phdr, sizeof(phdr), &bytes_read);
        if (bytes_read != sizeof(phdr)) break;
        
        if (phdr.p_type == PT_LOAD) {
            uint32_t end = phdr.p_vaddr + phdr.p_memsz;
            if (end > max_prog_addr) max_prog_addr = end;
        }
    }
    
    if (stack_bottom < max_prog_addr) {
        serial_puts("[ELF] ERROR: Stack overlaps with program segments!\n");
        vfs_close(f);
        notif_error("ELF Loader", "Stack overlaps with program segments");
        return -1;
    }

    uint32_t brk_start = (max_prog_addr + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    uint32_t brk_max = stack_bottom;
    
    if (brk_start >= brk_max) {
        serial_puts("[ELF] ERROR: No room for brk!\n");
        vfs_close(f);
        notif_error("ELF Loader", "No room for program heap");
        return -1;
    }
    
    uint32_t eflags;
    asm volatile("pushf; pop %0" : "=r"(eflags));
    int interrupts_were_enabled = (eflags & 0x200) ? 1 : 0;
    
    asm volatile("cli");

    dir = elf_create_user_directory();
    if (!dir) {
        serial_puts("[ELF] Failed to create page directory\n");
        vfs_close(f);
        if (interrupts_were_enabled) asm volatile("sti");
        notif_error("ELF Loader", "Out of memory: target page directory failed");
        return -1;
    }
    
    uint32_t old_cr3;
    asm volatile("mov %%cr3, %0" : "=r"(old_cr3));
    asm volatile("mov %0, %%cr3" : : "r"(dir));
    
    vfs_lseek(f, ehdr.e_phoff, 0);
    for (int i = 0; i < ehdr.e_phnum; i++) {
        Elf32_Phdr phdr;
        uint32_t bytes_read = 0;
        vfs_read(f, &phdr, sizeof(phdr), &bytes_read);
        if (bytes_read != sizeof(phdr)) break;
        
        if (phdr.p_type == PT_LOAD) {
            if (elf_map_phdr(dir, &phdr, f) != 0) {
                serial_puts("[ELF] Failed to map segment\n");
                asm volatile("mov %0, %%cr3" : : "r"(old_cr3));
                vfs_close(f);
                if (interrupts_were_enabled) asm volatile("sti");
                notif_printf(NOTIF_ERROR, "ELF Loader", "Failed to map segment %d for %s", i, path);
                return -1;
            }
        }
    }
    
    vfs_close(f);
    
    uint32_t user_esp = elf_setup_stack_with_args(dir, argc, argv);
    if (user_esp == 0) {
        serial_puts("[ELF] Failed to setup stack with args\n");
        asm volatile("mov %0, %%cr3" : : "r"(old_cr3));
        if (interrupts_were_enabled) asm volatile("sti");
        notif_error("ELF Loader", "Failed to allocate user stack space");
        return -1;
    }
    
    asm volatile("mov %0, %%cr3" : : "r"(old_cr3));
    
    serial_puts("[ELF] Registering process in scheduler...\n");
    task_t* new_task = task_create((uint32_t)ehdr.e_entry, (uint32_t)dir, brk_start, brk_max, user_esp);
    serial_puts("[ELF] Task successfully created for executable!\n");
    
    if (interrupts_were_enabled) asm volatile("sti");
    
    if (!new_task) {
        serial_puts("[ELF] Failed to create task\n");
        return -1;
    }
    
    return (int)new_task->id;
}
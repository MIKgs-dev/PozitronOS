#include "kernel/task.h"
#include "kernel/memory.h"
#include "kernel/paging.h"
#include "drivers/serial.h"
#include "lib/string.h"
#include "core/gdt.h"
#include "kernel/notif.h"
#include "gui/gui.h"
#include "fs/vfs.h"
#include "core/isr.h"
#include "kernel/fs_watch.h"
#include "kernel/clipboard.h"
#include "kernel/fs_opbuf.h"
#include "drivers/audio.h"

task_t* task_list_head = NULL;
task_t* current_task = NULL;
static uint32_t next_pid = 1;
page_directory_t* kernel_page_directory = NULL;

typedef struct dead_task_node {
    task_t* task;
    struct dead_task_node* next;
} dead_task_node_t;

static dead_task_node_t* dead_list = NULL;

static void reaper_add(task_t* t) {
    dead_task_node_t* node = (dead_task_node_t*)kmalloc(sizeof(dead_task_node_t));
    if (!node) {
        return;
    }
    node->task = t;
    node->next = dead_list;
    dead_list = node;
}

static void task_free_address_space(task_t* t) {
    if (t->page_directory == 0) return;

    page_directory_t* dir = (page_directory_t*)t->page_directory;
    page_directory_t* kdir = kernel_page_directory;

    for (uint32_t i = 0; i < 1024; i++) {
        uint32_t user_pde = dir->entries[i];
        uint32_t kern_pde = kdir ? kdir->entries[i] : 0;

        if (!(user_pde & PAGE_PRESENT)) {
            continue;
        }

        if ((kern_pde & PAGE_PRESENT) &&
            ((user_pde & 0xFFFFF000) == (kern_pde & 0xFFFFF000))) {
            continue;
        }

        if (user_pde & 0x80) {
            continue;
        }

        page_table_t* table = (page_table_t*)(user_pde & 0xFFFFF000);

        for (uint32_t j = 0; j < 1024; j++) {
            uint32_t pte = table->entries[j];
            if (!(pte & PAGE_PRESENT)) continue;
            if (pte & 0x80) continue;

            uint32_t phys = pte & 0xFFFFF000;
            if (phys != 0) {
                free_frame(phys);
            }
        }

        kfree_aligned(table);
    }

    kfree_aligned(dir);
    t->page_directory = 0;
}

static void task_destroy(task_t* t) {
    for (int i = 0; i < MAX_PROCESS_FILES; i++) {
        if (t->file_table[i] != NULL) {
            vfs_close(t->file_table[i]);
            t->file_table[i] = NULL;
        }
    }

    fs_watch_cleanup_by_pid(t->id);

    clipboard_watch_cleanup_by_pid(t->id);

    fs_opbuf_cleanup_by_pid(t->id);

    wm_destroy_windows_by_pid(t->id);

    task_free_address_space(t);

    if (t->kstack != 0) {
        void* kstack_base = (void*)(t->kstack - KERNEL_STACK_SIZE);
        kfree_aligned(kstack_base);
        t->kstack = 0;
    }

    kfree(t);
}

void task_reap(void) {
    while (dead_list) {
        dead_task_node_t* node = dead_list;
        dead_list = node->next;

        task_t* t = node->task;
        kfree(node);

        task_destroy(t);
    }
}

static inline void* get_fpu_aligned_ptr(task_t* task) {
    uint32_t addr = (uint32_t)task->fpu_context_raw;
    addr = (addr + 15) & ~15;
    return (void*)addr;
}

void task_init(uint32_t kernel_cr3) {
    serial_puts("[TASK] Initializing multitasking...\n");

    kernel_page_directory = (page_directory_t*)kernel_cr3;

    task_t* kernel_task = (task_t*)kmalloc(sizeof(task_t));
    if (!kernel_task) {
        notif_error("Task Mgr", "Critical: Failed to allocate memory for Kernel Task (PID 0)");
        while(1);
    }

    kernel_task->id = 0;
    kernel_task->esp = 0;
    kernel_task->kstack = 0;
    kernel_task->page_directory = kernel_cr3;
    kernel_task->state = TASK_STATE_RUNNING;
    kernel_task->sleep_ticks = 0;

    for (int i = 0; i < MAX_PROCESS_FILES; i++) {
        kernel_task->file_table[i] = NULL;
    }

    kernel_task->cwd[0] = '/';
    kernel_task->cwd[1] = '\0';
    strcpy(kernel_task->username, "root");
    kernel_task->uid = 0;
    kernel_task->gid = 0;
    kernel_task->brk_start = 0;
    kernel_task->brk_end   = 0;
    kernel_task->brk_max   = 0;

    kernel_task->next = kernel_task;

    task_list_head = kernel_task;
    current_task = kernel_task;

    serial_puts("[TASK] Multitasking initialized. Kernel task (PID 0) ready.\n");
}

void task_update_timers(void) {
    if (!task_list_head) return;

    task_t* curr = task_list_head;
    do {
        if (curr->state == TASK_STATE_SLEEPING) {
            if (curr->sleep_ticks > 0) {
                curr->sleep_ticks--;
            }

            if (curr->sleep_ticks == 0) {
                curr->state = TASK_STATE_READY;
            }
        }
        curr = curr->next;
    } while (curr != task_list_head);
}

task_t* task_create(uint32_t entry_point, uint32_t page_dir, uint32_t brk_start, uint32_t brk_max, uint32_t useresp) {
    task_t* new_task = (task_t*)kmalloc(sizeof(task_t));
    if (!new_task) {
        notif_printf(NOTIF_ERROR, "Task Mgr", "Failed to allocate TCB for entry point: 0x%08X", entry_point);
        return NULL;
    }

    memset(new_task->fpu_context_raw, 0, 512 + 16);
    uint32_t fpu_addr = (uint32_t)new_task->fpu_context_raw;
    fpu_addr = (fpu_addr + 15) & ~15;
    void* new_fpu_ptr = (void*)fpu_addr;

    asm volatile(
        "fninit\n\t"
        "fxsave %0"
        : "=m"(*(char*)new_fpu_ptr)
    );

    new_task->id = next_pid++;
    new_task->page_directory = page_dir;
    new_task->state = TASK_STATE_READY;
    new_task->sleep_ticks = 0;

    if (current_task) {
        strncpy(new_task->username, current_task->username, 31);
        new_task->username[31] = '\0';
        new_task->uid = current_task->uid;
        new_task->gid = current_task->gid;
        strncpy(new_task->cwd, current_task->cwd, 255);
        new_task->cwd[255] = '\0';
    } else {
        strcpy(new_task->username, "root");
        new_task->uid = 0;
        new_task->gid = 0;
        new_task->cwd[0] = '/';
        new_task->cwd[1] = '\0';
    }

    for (int i = 0; i < MAX_PROCESS_FILES; i++) {
        new_task->file_table[i] = NULL;
    }

    new_task->brk_start = brk_start;
    new_task->brk_end   = brk_start;
    new_task->brk_max   = brk_max;

    uint32_t kstack_mem = (uint32_t)kmalloc_aligned(KERNEL_STACK_SIZE, 16);
    if (!kstack_mem) {
        notif_printf(NOTIF_ERROR, "Task Mgr", "Failed to allocate K-Stack for PID: %d", new_task->id);
        kfree(new_task);
        return NULL;
    }

    new_task->kstack = kstack_mem + KERNEL_STACK_SIZE;

    registers_t* regs = (registers_t*)(new_task->kstack - sizeof(registers_t));
    memset(regs, 0, sizeof(registers_t));

    regs->eip = entry_point;
    regs->cs = 0x1B;
    regs->ss = 0x23;
    regs->useresp = useresp;
    regs->eflags = 0x200;

    regs->ds = 0x23;
    regs->es = 0x23;
    regs->fs = 0x23;
    regs->gs = 0x23;

    new_task->esp = (uint32_t)regs;

    new_task->next = task_list_head->next;
    task_list_head->next = new_task;

    serial_puts("[TASK] Created process PID: ");
    serial_puts_num(new_task->id);
    serial_puts("\n");

    return new_task;
}

uint32_t task_switch(uint32_t current_esp) {
    if (!current_task) return current_esp;

    current_task->esp = current_esp;

    void* current_fpu = get_fpu_aligned_ptr(current_task);
    asm volatile("fxsave %0" : "=m"(*(char*)current_fpu));

    task_t* next_task = current_task->next;

    while (next_task != current_task &&
           next_task->state != TASK_STATE_READY &&
           next_task->state != TASK_STATE_RUNNING) {
        next_task = next_task->next;
    }

    if (next_task == current_task) {
        if (current_task->state == TASK_STATE_DEAD && current_task != task_list_head) {
            task_t* ktask = task_list_head;
            ktask->state = TASK_STATE_RUNNING;
            current_task = ktask;
            asm volatile("mov %0, %%cr3" : : "r"(ktask->page_directory));
            return ktask->esp;
        }
        return current_esp;
    }

    if (current_task->state == TASK_STATE_RUNNING) {
        current_task->state = TASK_STATE_READY;
    }
    next_task->state = TASK_STATE_RUNNING;
    current_task = next_task;

    asm volatile("mov %0, %%cr3" : : "r"(current_task->page_directory));

    if (current_task->id != 0) {
        tss_set_stack(0x10, current_task->kstack);
    }

    void* next_fpu = get_fpu_aligned_ptr(current_task);
    asm volatile("fxrstor %0" : : "m"(*(char*)next_fpu));

    return current_task->esp;
}

void task_exit(void) {
    asm volatile("cli");

    serial_puts("[TASK] Process exited: PID ");
    serial_puts_num(current_task->id);
    serial_puts("\n");

    task_t* die_task = current_task;

    task_t* prev = task_list_head;
    while (prev->next != die_task && prev->next != task_list_head) prev = prev->next;
    if (prev->next == die_task) {
        prev->next = die_task->next;
    }
    prev->next = die_task->next;
    die_task->state = TASK_STATE_DEAD;

    for (int i = 0; i < MAX_PROCESS_FILES; i++) {
        if (die_task->file_table[i] != NULL) {
            vfs_close(die_task->file_table[i]);
            die_task->file_table[i] = NULL;
        }
    }

    wm_destroy_windows_by_pid(die_task->id);

    fs_watch_cleanup_by_pid(die_task->id);

    clipboard_watch_cleanup_by_pid(die_task->id);

    fs_opbuf_cleanup_by_pid(die_task->id);

    audio_close_for_pid(die_task->id);

    reaper_add(die_task);

    asm volatile("int $0x20");

    while(1);
}

void task_kill_by_pid(uint32_t pid) {
    unsigned long flags;
    asm volatile("pushf; pop %0; cli" : "=g"(flags));

    task_t* prev = task_list_head;
    task_t* curr = task_list_head->next;

    while (curr != task_list_head) {
        if (curr->id == pid && curr->state != TASK_STATE_DEAD) {
            serial_puts("[TASK] Killing PID: ");
            serial_puts_num(pid);
            serial_puts("\n");

            if (curr == current_task) {
                asm volatile("push %0; popf" : : "g"(flags));
                task_exit();
                return;
            }

            prev->next = curr->next;
            curr->state = TASK_STATE_DEAD;

            audio_close_for_pid(curr->id);

            clipboard_watch_cleanup_by_pid(curr->id);

            fs_opbuf_cleanup_by_pid(curr->id);

            reaper_add(curr);

            asm volatile("push %0; popf" : : "g"(flags));
            return;
        }
        prev = curr;
        curr = curr->next;
    }

    notif_printf(NOTIF_WARNING, "Task Mgr", "Failed to kill PID %d: Process not found", pid);

    asm volatile("push %0; popf" : : "g"(flags));
}

task_t* task_get_current(void) {
    if (current_task) return current_task;

    task_t* curr = task_list_head;
    if (!curr) return NULL;

    do {
        if (curr->id != 0 && (curr->state == TASK_STATE_RUNNING || curr->state == TASK_STATE_READY)) {
            return curr;
        }
        curr = curr->next;
    } while (curr != task_list_head);

    return task_list_head;
}

void task_set_user(const char* username, uint32_t uid, uint32_t gid) {
    if (!current_task) return;

    if (username) {
        strncpy(current_task->username, username, 31);
        current_task->username[31] = '\0';
    } else {
        strcpy(current_task->username, "root");
    }
    current_task->uid = uid;
    current_task->gid = gid;

    serial_puts("[TASK] User set for PID ");
    serial_puts_num(current_task->id);
    serial_puts(": ");
    serial_puts(current_task->username);
    serial_puts(" (uid=");
    serial_puts_num(uid);
    serial_puts(")\n");
}

const char* task_get_username(void) {
    if (!current_task) return "root";
    return current_task->username;
}

uint32_t task_get_uid(void) {
    if (!current_task) return 0;
    return current_task->uid;
}

uint32_t task_get_gid(void) {
    if (!current_task) return 0;
    return current_task->gid;
}

void task_wakeup(task_t* t) {
    if (!t) return;
    if (t->state == TASK_STATE_DEAD) return;
    if (t->state == TASK_STATE_SLEEPING) {
        t->sleep_ticks = 0;
        t->state = TASK_STATE_READY;
    }
}

void task_kill_all_users(void) {
    if (!task_list_head) return;

    task_t* prev = task_list_head;
    task_t* curr = task_list_head->next;

    while (curr != task_list_head) {
        task_t* next = curr->next;
        if (curr->id != 0 && curr->state != TASK_STATE_DEAD) {
            prev->next = curr->next;
            curr->state = TASK_STATE_DEAD;

            audio_close_for_pid(curr->id);
            clipboard_watch_cleanup_by_pid(curr->id);
            fs_opbuf_cleanup_by_pid(curr->id);

            reaper_add(curr);
        } else {
            prev = curr;
        }
        curr = next;
    }
}
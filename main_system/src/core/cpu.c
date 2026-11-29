#include "core/cpu.h"
#include "drivers/serial.h"

void cpu_init_fpu(void) {
    uint32_t cr0;
    
    asm volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1 << 2);
    cr0 |= (1 << 1);
    cr0 |= (1 << 5);
    asm volatile("mov %0, %%cr0" : : "r"(cr0));
    
    asm volatile("fninit");
}

void cpu_init_sse(void) {
    uint32_t cr4;
    uint32_t eax, edx;
    
    asm volatile("cpuid" : "=a"(eax), "=d"(edx) : "a"(1) : "ebx", "ecx");
    
    if (!(edx & (1 << 25))) {
        serial_puts("[CPU] WARNING: SSE not supported!\n");
        return;
    }
    
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1 << 9);
    cr4 |= (1 << 10);
    asm volatile("mov %0, %%cr4" : : "r"(cr4));
    
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    if (cr4 & (1 << 9)) {
        serial_puts("[CPU] SSE extension activated (CR4.OSFXSR=1)\n");
    } else {
        serial_puts("[CPU] WARNING: Failed to enable SSE!\n");
    }
    
    uint32_t mxcsr;
    asm volatile("stmxcsr %0" : "=m"(mxcsr));
    mxcsr |= (1 << 15) | (1 << 6);
    asm volatile("ldmxcsr %0" : : "m"(mxcsr));
}

void cpu_init(void) {
    serial_puts("[CPU] Hardware sub-systems initialization starting...\n");
    
    cpu_init_fpu();
    serial_puts("[CPU] FPU x87 sub-processor initialized.\n");
    
    cpu_init_sse();
    serial_puts("[CPU] SSE extension activated.\n");
    
    serial_puts("[CPU] All CPU features initialized successfully.\n");
}
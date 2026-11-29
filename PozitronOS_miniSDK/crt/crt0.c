int main(int argc, char** argv);

__attribute__((naked))
void _start(void) {
    asm volatile(
        "movl (%%esp), %%eax\n"
        "leal 4(%%esp), %%ebx\n"
        "pushl %%ebx\n"
        "pushl %%eax\n"
        "call main\n"
        "addl $8, %%esp\n"
        "movl %%eax, %%ebx\n"
        "movl $1, %%eax\n"
        "int $0x80\n"
        "1: jmp 1b\n"
        : : : "eax", "ebx", "memory"
    );
}
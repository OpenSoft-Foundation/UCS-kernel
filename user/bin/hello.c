/* Example UCS /bin command. Uses only the int 0x80 write/exit syscalls. */

typedef unsigned long u64;

static long ucs_write(const char *buf, u64 len)
{
    long ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(1L), "D"(buf), "S"(len)
                     : "memory");
    return ret;
}

static u64 str_len(const char *s)
{
    u64 n = 0;
    while (s[n])
        n++;
    return n;
}

static void put_str(const char *s)
{
    ucs_write(s, str_len(s));
}

static void put_u64(u64 value)
{
    char digits[24];
    int i = 0;
    if (value == 0) {
        ucs_write("0", 1);
        return;
    }
    while (value > 0) {
        digits[i++] = (char)('0' + (value % 10));
        value /= 10;
    }
    while (i > 0) {
        i--;
        ucs_write(&digits[i], 1);
    }
}

int main(u64 *sp)
{
    u64 argc = sp[0];
    char *const *argv = (char *const *)(sp + 1);

    put_str("Hello from /bin/hello!\n");
    put_str("argc=");
    put_u64(argc);
    put_str("\n");
    for (u64 i = 0; i < argc; i++) {
        put_str("argv[");
        put_u64(i);
        put_str("]=");
        put_str(argv[i]);
        put_str("\n");
    }
    return 0;
}

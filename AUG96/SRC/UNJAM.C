/*
 * JAM/UNJAM Aug/96 - UNJAM decompressor.
 *
 * Reconstructed from AUG96/LST/UNJAM.lst and ported to portable C
 * suitable for Microsoft Visual C++ 6.0 (Win32 console application).
 *
 * Handles the Aug/96 header, copy flag, XOR-style encryption and the
 * adaptive code/complement selection used by the Aug/96 encoder.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DIC_SIZE   8192
#define BASE       256
#define NIL        256
#define UNUSED     0
#define FST_CODE   257

#ifndef JAM_SELFCHECK
#define JAM_SELFCHECK 0
#endif

#if defined(_MSC_VER)
#define JAM_INLINE __inline
#elif defined(__GNUC__)
#define JAM_INLINE __inline__
#else
#define JAM_INLINE
#endif

#define VERSION_TAG "Aug/96"

static unsigned char  *dic_name;
static unsigned short *dic_son;
static unsigned short *dic_dad;
static unsigned char  *key;
static unsigned char  *in_buf;
static unsigned char  *out_buf;
static unsigned char phrase_buf[DIC_SIZE];
static unsigned char  *mem_block = NULL;

static FILE *source_fp = NULL;
static FILE *target_fp = NULL;

static int buf_size = 8192;
static int key_len = 0;
static int encrypted = 0;
static int in_pos = 0;
static int in_len = 0;
static int out_pos = 0;
static int key_i = 0;
static unsigned char fog = 0;
static unsigned char veil = 0;

static unsigned long in_count = 0;
static unsigned long bitbuf = 0;
static unsigned long bits = 0;
static int code_len = 9;
static int available = FST_CODE - 1; /* 256 */

static int mapped = 0;
static int tagged = 0;
static int pure_char = 0;

/* Aug/96 adaptive code/complement accumulators. */
static unsigned long cost_a = 0;
static unsigned long cost_b = 0;

static int read_code(void);
static JAM_INLINE int read_bits(int len);
static JAM_INLINE unsigned char write_string(int code);
static void shrink(void);

static unsigned int crc16(const unsigned char *data, int len)
{
    unsigned long crc = 0;
    int i, j;

    for (i = 0; i < len; i++) {
        crc |= (unsigned long)data[i];
        for (j = 0; j < 8; j++) {
            crc <<= 1;
            if (crc & 0x01000000UL)
                crc ^= 0x01102100UL;
        }
        crc &= 0x00ffff00UL;
    }
    crc >>= 8;
    return (unsigned int)(crc & 0xffffUL);
}

static void fill_input(void)
{
    in_len = (int)fread(in_buf, 1, (size_t)buf_size, source_fp);
    in_pos = 0;
}

static JAM_INLINE int read_in_byte(void)
{
    if (in_pos == in_len) {
        fill_input();
        if (in_len <= 0)
            return EOF;
    }
    in_count++;
    return (int)in_buf[in_pos++];
}

static void flush_output(void)
{
    if (out_pos > 0) {
        (void)fwrite(out_buf, 1, (size_t)out_pos, target_fp);
        out_pos = 0;
    }
}

static JAM_INLINE void write_out_byte(int c)
{
    if (out_pos == buf_size)
        flush_output();
    out_buf[out_pos++] = (unsigned char)c;
}

static JAM_INLINE void write_out_data(const unsigned char *data, int len)
{
    while (len > 0) {
        int space = buf_size - out_pos;
        int n = (len < space) ? len : space;
        memcpy(out_buf + out_pos, data, (size_t)n);
        out_pos += n;
        data += n;
        len -= n;
        if (out_pos == buf_size)
            flush_output();
    }
}

static unsigned char decrypt_byte(unsigned char c)
{
    unsigned char p;

    if (key_len > 0)
        p = (unsigned char)(c ^ fog ^ veil ^ key[key_i]);
    else
        p = (unsigned char)(c ^ fog ^ veil);
    fog = p;
    if (key_len > 0) {
        key[key_i] = (unsigned char)(key[key_i] + key_i + 1);
        key_i++;
        if (key_i == key_len)
            key_i = 0;
    }
    return p;
}

static JAM_INLINE int read_bits(int len)
{
    int c;

    while (bits < (unsigned long)len) {
        c = read_in_byte();
        if (c == EOF)
            return EOF;
        if (encrypted)
            c = (int)decrypt_byte((unsigned char)c);
        bitbuf = (bitbuf << 8) | (unsigned long)(unsigned char)c;
        bits += 8;
    }
    bits -= (unsigned long)len;
    return (int)((bitbuf >> bits) & ((1UL << len) - 1UL));
}

static int read_code(void)
{
    int val;

    if (!tagged) {
        val = read_bits(code_len);
        if (val == EOF)
            return EOF;
        if (!mapped) {
            if (val <= available) {
                if ((1 << code_len) > val + available + 1)
                    mapped = 1;
            } else {
                val -= available + 1;
                tagged = 1;
                pure_char = 1;
            }
        } else {
            mapped = 0;
            if (val <= available - BASE) {
                if ((1 << code_len) > val + available - BASE + 1)
                    mapped = 1;
                val += BASE;
            } else {
                val -= (available + 1 - BASE);
                tagged = 1;
                pure_char = 1;
                val += BASE;
            }
        }
    } else {
        if (pure_char) {
            val = read_bits(8);
            pure_char = 0;
        } else {
            int tag = read_bits(1);
            if (tag == EOF)
                return EOF;
            if (tag == 0) {
                val = read_bits(8);
            } else {
                tagged = 0;
                val = read_bits(code_len);
                if (val == EOF)
                    return EOF;
                if (val > available - BASE) {
                    val -= (available - BASE + 1);
                    tagged = 1;
                    pure_char = 1;
                    val += BASE;
                } else {
                    if ((1 << code_len) > val + available - BASE + 1)
                        mapped = 1;
                    val += BASE;
                }
            }
        }
    }

    if (val >= FST_CODE) {
        int original = val;
        int alternate = available - val + FST_CODE;

        if (cost_b < cost_a) {
            val = alternate;
            cost_a += (unsigned long)alternate;
            cost_b += (unsigned long)original;
        } else {
            cost_a += (unsigned long)original;
            cost_b += (unsigned long)alternate;
        }
        if (cost_a > 0x11170UL || cost_b > 0x11170UL) {
            cost_a >>= 1;
            cost_b >>= 1;
        }
    }
    return val;
}

static JAM_INLINE unsigned char write_string(int code)
{
    unsigned char c;
    int i = code;
    int pos = DIC_SIZE;

    while (dic_dad[i] != NIL) {
        phrase_buf[--pos] = dic_name[i];
        i = (int)dic_dad[i];
    }
    c = dic_name[i];
    phrase_buf[--pos] = c;
    write_out_data(phrase_buf + pos, DIC_SIZE - pos);
    return c;
}

static void shrink(void)
{
    unsigned short *son = dic_son;
    unsigned short *dad = dic_dad;
    unsigned char *name = dic_name;
    int i, j, k;
    int avail = available;

    /* Step one: mark leaves, reconstruct the tree structure, and
       transform the tree to well-formed. */
    for (i = avail - 1; i >= FST_CODE; i--) {
        j = (int)dad[i];
        if (son[j] == NIL)
            son[j] = UNUSED;
        if (son[i] == NIL) {
            son[i] = UNUSED;
            if (i < avail)
                avail = i;
            continue;
        }
        if (son[i] == UNUSED)
            son[i] = NIL;
        if (son[j] == UNUSED)
            son[j] = NIL;
        dad[i] = son[j];
        son[j] = (unsigned short)i;
    }
    for (i = 0; i < FST_CODE; i++) {
        if (son[i] == UNUSED)
            son[i] = NIL;
    }

    /* Step two: move unused nodes to the end of the array. */
    i = 0;
    while (i < avail) {
        j = (int)son[i];
        if (j != NIL && j > avail) {
            name[avail] = name[j];
            son[avail] = son[j];
            dad[avail] = dad[j];
            son[i] = (unsigned short)avail;
            son[j] = UNUSED;
            do {
                avail++;
            } while (son[avail] != UNUSED);
        }

        j = (int)dad[i];
        if (j != NIL && j > avail) {
            name[avail] = name[j];
            son[avail] = son[j];
            dad[avail] = dad[j];
            dad[i] = (unsigned short)avail;
            son[j] = UNUSED;
            do {
                avail++;
            } while (son[avail] != UNUSED);
        }
        i++;
    }

    /* Step three: transform the tree back to its original form. */
    for (i = 0; i < avail; i++) {
        j = (int)son[i];
        son[i] = NIL;
        while (j != NIL) {
            k = (int)dad[j];
            dad[j] = (unsigned short)i;
            j = k;
        }
    }
    available = avail;
}

static int allocate_memory(void)
{
    unsigned long total;

    for (;;) {
        total = (unsigned long)DIC_SIZE * 5UL
              + (unsigned long)key_len
              + (unsigned long)buf_size * 2UL;
        mem_block = (unsigned char *)malloc((size_t)total);
        if (mem_block != NULL)
            break;
        if (buf_size <= 256)
            break;
        buf_size >>= 1;
    }
    if (mem_block == NULL)
        return 0;

    dic_name = mem_block;
    dic_son = (unsigned short *)(mem_block + DIC_SIZE);
    dic_dad = (unsigned short *)(mem_block + DIC_SIZE * 3);
    key = mem_block + DIC_SIZE * 5;
    in_buf = key + key_len;
    out_buf = in_buf + buf_size;
    return 1;
}

#if JAM_SELFCHECK
static int selfcheck_program(const char *path)
{
    FILE *fp;
    long len;
    unsigned char *buf;
    unsigned int crc, stored;

    fp = fopen(path, "rb");
    if (fp == NULL)
        return -1;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return -1;
    }
    len = ftell(fp);
    if (len < 2 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return (len < 2) ? -2 : -1;
    }
    buf = (unsigned char *)malloc((size_t)len);
    if (buf == NULL) {
        fclose(fp);
        return -1;
    }
    if (fread(buf, 1, (size_t)len, fp) != (size_t)len) {
        free(buf);
        fclose(fp);
        return -1;
    }
    fclose(fp);

    crc = crc16(buf, (int)(len - 2));
    stored = (unsigned int)buf[len - 2]
           | ((unsigned int)buf[len - 1] << 8);
    free(buf);
    return (crc == stored) ? 1 : 0;
}
#endif

static void print_percent(int percent)
{
    if (percent >= 100) {
        putchar('1');
        putchar('0');
        putchar('0');
    } else {
        if (percent >= 10)
            putchar('0' + percent / 10);
        putchar('0' + percent % 10);
    }
}

static int calc_percent(unsigned long done, unsigned long total)
{
    if (total == 0)
        return 0;
    if (done >= 0x1000000UL)
        return (int)(((done >> 7) * 100UL) / (total >> 7));
    return (int)((done * 100UL) / total);
}

static void update_progress(unsigned long done, unsigned long total,
                            int *last_percent)
{
    int percent = calc_percent(done, total);

    if (percent > *last_percent) {
        int n = (*last_percent >= 100) ? 4
              : (*last_percent >= 10) ? 3 : 2;
        int i;
        for (i = 0; i < n; i++)
            putchar('\b');
        *last_percent = percent;
        print_percent(percent);
        putchar('%');
    }
}

static void erase_progress(int last_percent)
{
    int n = (last_percent >= 100) ? 4
          : (last_percent >= 10) ? 3 : 2;
    int i;
    for (i = 0; i < n; i++)
        putchar('\b');
}

int main(int argc, char *argv[])
{
    int i;
    int ch;
    int flag;
    int code = EOF;
    int old_code = NIL;
    int last_percent = 0;
    unsigned int header_crc;
    unsigned int calc_crc;
    unsigned long source_len = 0;
    FILE *test_fp;

    if (argc != 3 && argc != 4) {
        puts("extraction utility for jam " VERSION_TAG);
        puts("only 48kb memory needed");
        puts("by W. Jiang, " VERSION_TAG);
        puts("usage: unjam jamfile newfile [password]");
        return 1;
    }

    if (argc == 4)
        key_len = (int)strlen(argv[3]);

    if (!allocate_memory()) {
        puts("Fail to allocate memory.");
        return 1;
    }

#if JAM_SELFCHECK
    {
        int check = selfcheck_program(argv[0]);
        if (check < 0) {
            puts("Fail to perform selfcheck.");
            free(mem_block);
            return 1;
        }
        if (check == 0) {
            puts("Program tampered!");
            free(mem_block);
            return 1;
        }
    }
#endif

    source_fp = fopen(argv[1], "rb");
    if (source_fp == NULL) {
        puts("Fail to open source file.");
        free(mem_block);
        return 1;
    }
    if (fseek(source_fp, 0, SEEK_END) == 0) {
        long pos = ftell(source_fp);
        if (pos > 0)
            source_len = (unsigned long)pos;
        (void)fseek(source_fp, 0, SEEK_SET);
    }

    flag = read_in_byte();
    if (flag == EOF || (flag & 0xFC) != 0) {
        puts("Not a jammed file.");
        fclose(source_fp);
        free(mem_block);
        return 1;
    }

    {
        int low = read_in_byte();
        int high = read_in_byte();
        header_crc = (unsigned int)(unsigned char)low
                   | ((unsigned int)(unsigned char)high << 8);
    }

    encrypted = (flag & 2) ? 1 : 0;
    if (encrypted) {
        if (argc != 4) {
            puts("Password missing.");
            fclose(source_fp);
            free(mem_block);
            return 1;
        }
        for (i = 0; i < key_len; i++)
            key[i] = (unsigned char)argv[3][i];
        veil = 0;
        for (i = 0; i < key_len; i++)
            veil ^= key[i];
        fog = 0;
        key_i = 0;
        calc_crc = crc16(key, key_len);
        if (calc_crc != header_crc) {
            puts("Invalid password.");
            fclose(source_fp);
            free(mem_block);
            return 1;
        }
    }

    test_fp = fopen(argv[2], "rb");
    if (test_fp != NULL) {
        fclose(test_fp);
        printf("Overwrite? ");
        do {
            ch = getchar();
        } while (ch != 'y' && ch != 'Y' && ch != 'n' && ch != 'N' && ch != EOF);
        if (ch == 'n' || ch == 'N' || ch == EOF) {
            fclose(source_fp);
            free(mem_block);
            return 0;
        }
    }

    target_fp = fopen(argv[2], "wb");
    if (target_fp == NULL) {
        puts("Fail to open target file.");
        fclose(source_fp);
        free(mem_block);
        return 1;
    }

    if (flag & 1) {
        /* Stored (uncompressed) file. */
        printf("Extracting ...");
        for (;;) {
            int v = read_in_byte();
            if (v == EOF)
                break;
            if (encrypted)
                write_out_byte((int)decrypt_byte((unsigned char)v));
            else
                write_out_byte(v);
        }
        flush_output();
        free(mem_block);
        fclose(target_fp);
        fclose(source_fp);
        printf(", OK.");
        return 0;
    }

    /* Clear the dictionary. */
    for (i = 0; i < FST_CODE; i++) {
        dic_name[i] = (unsigned char)i;
        dic_son[i] = NIL;
        dic_dad[i] = NIL;
    }

    printf("0%%");

    for (;;) {
        unsigned char c;

        code = read_code();
        if (code == EOF || code == NIL || code > available)
            break;

        if (code < available || old_code == NIL) {
            c = write_string(code);
        } else {
            c = write_string(old_code);
            write_out_byte((int)c);
        }

        if (old_code != NIL) {
            dic_name[available] = c;
            dic_son[available] = NIL;
            dic_dad[available] = (unsigned short)old_code;
        }
        available++;
        if (available == (1 << code_len))
            code_len++;
        old_code = code;

        if (available == DIC_SIZE) {
            shrink();
            cost_a = 0;
            cost_b = 0;
            while (available <= (1 << (code_len - 1)))
                code_len--;
            available--;
            old_code = NIL;
            update_progress(in_count, source_len, &last_percent);
        }
    }

    if (out_pos != 0)
        flush_output();

    free(mem_block);
    fclose(target_fp);
    fclose(source_fp);

    erase_progress(last_percent);

    if (code != EOF) {
        printf("Bad code.");
        return 1;
    }
    printf("OK.");
    return 0;
}

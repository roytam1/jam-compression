/*
 * JAM/UNJAM Aug/96 - JAM compressor.
 *
 * Reconstructed from AUG96/LST/JAM.lst and ported to portable C
 * suitable for Microsoft Visual C++ 6.0 (Win32 console application).
 *
 * The on-disk format and compression algorithm are the Aug/96 format:
 *   - 3-byte header (flag byte, optional 16-bit password CRC)
 *   - enhanced LZ78 dictionary (8192 entries)
 *   - adaptive code/complement selection before the code refiner
 *   - XOR-style stream encryption
 *
 * DOS-specific interrupt I/O and the DOS self-check appended to the .COM
 * files have been replaced by stdio.  The optional self-check can be
 * enabled by defining JAM_SELFCHECK (requires a 2-byte CRC appended to
 * the executable).
 *
 * Optional enhanced format extension (compile with JAM_ENHANCED, -e option,
 * header flag bit 0x04): a 4-byte original length follows the normal 3-byte
 * header, followed by an adaptive arithmetic-coded LZ78 code stream.  By
 * default JAM writes the original legacy format, which can be unpacked by
 * the original DOS UNJAM.  In enhanced mode small inputs still fall back to
 * the legacy encoding when it is smaller.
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

#ifdef JAM_ENHANCED
#if defined(_MSC_VER)
typedef unsigned __int64 jam_u64;
#elif defined(__GNUC__)
typedef unsigned long long jam_u64;
#else
typedef unsigned long jam_u64;
#endif
#define ENH_MAX_TOTAL 16384UL
#define ENH_EOF       NIL
#endif

#define VERSION_TAG "Aug/96"

/* Dictionary arrays are laid out in one block of 5 bytes per entry,
   matching the original 16-bit Turbo C structure size. */
static unsigned char  *dic_name;
static unsigned short *dic_son;
static unsigned short *dic_next;
static unsigned char  *key;
static unsigned char  *in_buf;
static unsigned char  *out_buf;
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

static unsigned long bitbuf = 0;
static int bits = 0;
static int code_len = 9;
static int available = FST_CODE;

/* Code refiner state. */
static int ref_tagged = 0;
static int ref_val = DIC_SIZE;
static int ref_shifted = 0;
static int ref_len = 0;

/* Aug/96 adaptive code/complement accumulators. */
static unsigned long cost_a = 0;
static unsigned long cost_b = 0;

/* Number of compressed payload bytes produced. */
static unsigned long out_bytes = 0;

#ifdef JAM_ENHANCED
/* Adaptive arithmetic model and coder for the enhanced format. */
static unsigned short enh_freq[DIC_SIZE];
static unsigned long enh_tree[DIC_SIZE + 1];
static unsigned long enh_seen_tree[DIC_SIZE + 1];
static unsigned long enh_total = 0;
static int enh_distinct = 0;
static int enh_range = 0;

static unsigned long ac_enc_low = 0;
static unsigned long ac_enc_high = 0xFFFFFFFFUL;
static unsigned int ac_enc_pending = 0;
static unsigned long ac_enc_bitbuf = 0;
static int ac_enc_bitcount = 0;

#endif

static JAM_INLINE void write_bits(int val, int len);
static JAM_INLINE void write_byte(int c);
static unsigned char encrypt_byte(unsigned char c);
static void write_code(int val);
static void shrink(void);

#ifdef JAM_ENHANCED
static void enh_tree_add(int pos, unsigned long delta)
{
    for (; pos <= DIC_SIZE; pos += pos & -pos)
        enh_tree[pos] += delta;
}

static unsigned long enh_tree_sum(int pos)
{
    unsigned long s = 0;
    for (; pos > 0; pos -= pos & -pos)
        s += enh_tree[pos];
    return s;
}

static void enh_seen_add(int pos, unsigned long delta)
{
    for (; pos <= DIC_SIZE; pos += pos & -pos)
        enh_seen_tree[pos] += delta;
}

static unsigned long enh_seen_sum(int pos)
{
    unsigned long s = 0;
    for (; pos > 0; pos -= pos & -pos)
        s += enh_seen_tree[pos];
    return s;
}

static void enh_encoder_init(void)
{
    memset(enh_freq, 0, sizeof(enh_freq));
    memset(enh_tree, 0, sizeof(enh_tree));
    memset(enh_seen_tree, 0, sizeof(enh_seen_tree));
    enh_total = 0;
    enh_distinct = 0;
    enh_range = 0;
    ac_enc_low = 0;
    ac_enc_high = 0xFFFFFFFFUL;
    ac_enc_pending = 0;
    ac_enc_bitbuf = 0;
    ac_enc_bitcount = 0;
}

static void enh_model_set_range(int range)
{
    if (range < enh_range) {
        int i;
        for (i = range; i < enh_range; i++) {
            if (enh_freq[i] != 0) {
                enh_total -= enh_freq[i];
                enh_tree_add(i + 1, 0UL - (unsigned long)enh_freq[i]);
                enh_seen_add(i + 1, 0UL - 1UL);
                enh_freq[i] = 0;
                enh_distinct--;
            }
        }
        enh_range = range;
    } else if (range > enh_range) {
        enh_range = range;
    }
}

static void enh_model_rescale(void)
{
    int i;
    unsigned long total = 0;

    memset(enh_tree, 0, sizeof(enh_tree));
    for (i = 0; i < enh_range; i++) {
        if (enh_freq[i] != 0) {
            enh_freq[i] = (unsigned short)((enh_freq[i] + 1) >> 1);
            total += enh_freq[i];
            enh_tree_add(i + 1, enh_freq[i]);
        }
    }
    enh_total = total;
}

static void enh_model_update(int sym, int was_unseen)
{
    if (was_unseen) {
        enh_freq[sym] = 1;
        enh_distinct++;
        enh_seen_add(sym + 1, 1UL);
    } else {
        enh_freq[sym]++;
    }
    enh_total++;
    enh_tree_add(sym + 1, 1UL);
    if (enh_total > ENH_MAX_TOTAL)
        enh_model_rescale();
}

static void enh_put_bit(int bit)
{
    ac_enc_bitbuf = (ac_enc_bitbuf << 1) | (unsigned long)(bit ? 1 : 0);
    ac_enc_bitcount++;
    if (ac_enc_bitcount == 8) {
        unsigned char c = (unsigned char)(ac_enc_bitbuf & 0xffUL);
        if (encrypted)
            c = encrypt_byte(c);
        write_byte((int)c);
        out_bytes++;
        ac_enc_bitbuf = 0;
        ac_enc_bitcount = 0;
    }
}

static void enh_emit_bit(int bit)
{
    enh_put_bit(bit);
    while (ac_enc_pending > 0) {
        enh_put_bit(bit ^ 1);
        ac_enc_pending--;
    }
}

static void enh_ac_encode(unsigned long cum_low, unsigned long cum_high,
                          unsigned long total)
{
    jam_u64 range = (jam_u64)ac_enc_high - (jam_u64)ac_enc_low + 1;

    ac_enc_high = ac_enc_low
                + (unsigned long)((range * cum_high) / total) - 1;
    ac_enc_low = ac_enc_low
               + (unsigned long)((range * cum_low) / total);

    for (;;) {
        if (ac_enc_high < 0x80000000UL) {
            enh_emit_bit(0);
        } else if (ac_enc_low >= 0x80000000UL) {
            enh_emit_bit(1);
            ac_enc_low -= 0x80000000UL;
            ac_enc_high -= 0x80000000UL;
        } else if (ac_enc_low >= 0x40000000UL && ac_enc_high < 0xC0000000UL) {
            ac_enc_pending++;
            ac_enc_low -= 0x40000000UL;
            ac_enc_high -= 0x40000000UL;
        } else {
            break;
        }
        ac_enc_low <<= 1;
        ac_enc_high = (ac_enc_high << 1) | 1UL;
    }
}

static void enh_ac_finish(void)
{
    ac_enc_pending++;
    if (ac_enc_low < 0x40000000UL)
        enh_emit_bit(0);
    else
        enh_emit_bit(1);
    if (ac_enc_bitcount > 0) {
        unsigned char c = (unsigned char)
            ((ac_enc_bitbuf << (8 - ac_enc_bitcount)) & 0xffUL);
        if (encrypted)
            c = encrypt_byte(c);
        write_byte((int)c);
        out_bytes++;
        ac_enc_bitbuf = 0;
        ac_enc_bitcount = 0;
    }
}

static void enh_encode_symbol(int sym, int range)
{
    unsigned long unseen;
    unsigned long total_mass;
    unsigned long freq;
    int was_unseen;

    enh_model_set_range(range);
    unseen = (unsigned long)(range - enh_distinct);
    total_mass = enh_total + unseen;
    freq = (unsigned long)enh_freq[sym];
    was_unseen = (freq == 0);

    if (!was_unseen) {
        unsigned long cum_low = enh_tree_sum(sym);
        enh_ac_encode(cum_low, cum_low + freq, total_mass);
    } else {
        unsigned long rank = (unsigned long)sym - enh_seen_sum(sym);
        enh_ac_encode(enh_total, total_mass, total_mass);
        enh_ac_encode(rank, rank + 1UL, unseen);
    }
    enh_model_update(sym, was_unseen);
}

#endif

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

static JAM_INLINE int read_byte(void)
{
    if (in_pos == in_len) {
        fill_input();
        if (in_len <= 0)
            return EOF;
    }
    return (int)in_buf[in_pos++];
}

static void flush_output(void)
{
    if (out_pos > 0) {
        (void)fwrite(out_buf, 1, (size_t)out_pos, target_fp);
        out_pos = 0;
    }
}

static JAM_INLINE void write_byte(int c)
{
    if (out_pos == buf_size)
        flush_output();
    out_buf[out_pos++] = (unsigned char)c;
}

static unsigned char encrypt_byte(unsigned char c)
{
    unsigned char out;

    if (key_len > 0)
        out = (unsigned char)(fog ^ c ^ veil ^ key[key_i]);
    else
        out = (unsigned char)(fog ^ c ^ veil);
    fog = c;
    if (key_len > 0) {
        key[key_i] = (unsigned char)(key[key_i] + key_i + 1);
        key_i++;
        if (key_i == key_len)
            key_i = 0;
    }
    return out;
}

static JAM_INLINE void write_bits(int val, int len)
{
    bitbuf = (bitbuf << len) | (unsigned long)val;
    bits += len;
    while (bits >= 8) {
        unsigned char c;
        bits -= 8;
        c = (unsigned char)((bitbuf >> bits) & 0xffUL);
        if (encrypted)
            c = encrypt_byte(c);
        write_byte(c);
        out_bytes++;
    }
}

static void write_code(int val)
{
    if (val >= FST_CODE) {
        int original = val;
        int alternate = available - val + BASE;

        if (cost_b < cost_a)
            val = alternate;
        cost_a += (unsigned long)original;
        cost_b += (unsigned long)alternate;
        if (cost_a > 0x11170UL || cost_b > 0x11170UL) {
            cost_a >>= 1;
            cost_b >>= 1;
        }
    }

    if (!ref_tagged) {
        if (ref_val == DIC_SIZE) {
            if (val + available < (1 << code_len)) {
                ref_val = val;
                ref_shifted = val + available;
                ref_len = code_len;
            } else {
                write_bits(val, code_len);
            }
        } else {
            if (val < BASE) {
                write_bits(ref_shifted, ref_len);
                ref_val = DIC_SIZE;
                ref_tagged = 1;
                write_bits(val, 8);
            } else {
                write_bits(ref_val, ref_len);
                ref_val = DIC_SIZE;
                val -= BASE;
                if (val + available - BASE < (1 << code_len)) {
                    ref_val = val;
                    ref_shifted = val + available - BASE;
                    ref_len = code_len;
                } else {
                    write_bits(val, code_len);
                }
            }
        }
    } else {
        if (ref_val == DIC_SIZE) {
            if (val < BASE) {
                write_bits(val, 9);
            } else {
                val -= BASE;
                if (val + available - BASE < (1 << code_len)) {
                    ref_val = val;
                    ref_shifted = val + available - BASE;
                    ref_len = code_len;
                } else {
                    write_bits((1 << code_len) | val, code_len + 1);
                    ref_tagged = 0;
                }
            }
        } else {
            if (val < BASE) {
                write_bits((1 << ref_len) | ref_shifted, ref_len + 1);
                ref_val = DIC_SIZE;
                write_bits(val, 8);
            } else {
                write_bits((1 << ref_len) | ref_val, ref_len + 1);
                ref_val = DIC_SIZE;
                ref_tagged = 0;
                val -= BASE;
                if (val + available - BASE < (1 << code_len)) {
                    ref_val = val;
                    ref_shifted = val + available - BASE;
                    ref_len = code_len;
                } else {
                    write_bits(val, code_len);
                }
            }
        }
    }
}

static void shrink(void)
{
    unsigned short *son = dic_son;
    unsigned short *next = dic_next;
    unsigned char *name = dic_name;
    int i, j;
    int avail = available;

    /* Step one: delete all leaves and reconstruct the tree structure. */
    for (i = 0; i < avail; i++) {
        j = (int)son[i];
        if (j == UNUSED)
            continue;
        while (j != NIL && son[j] == NIL) {
            son[j] = UNUSED;
            j = (int)next[j];
        }
        son[i] = (unsigned short)j;

        j = (int)next[i];
        while (j != NIL && son[j] == NIL) {
            son[j] = UNUSED;
            j = (int)next[j];
        }
        next[i] = (unsigned short)j;
    }

    avail = FST_CODE;
    while (son[avail] != UNUSED)
        avail++;

    /* Step two: move unused nodes to the end of the array. */
    i = 0;
    while (i < avail) {
        j = (int)son[i];
        if (j != NIL && j > avail) {
            name[avail] = name[j];
            son[avail] = son[j];
            next[avail] = next[j];
            son[i] = (unsigned short)avail;
            son[j] = UNUSED;
            do {
                avail++;
            } while (son[avail] != UNUSED);
        }

        j = (int)next[i];
        if (j != NIL && j > avail) {
            name[avail] = name[j];
            son[avail] = son[j];
            next[avail] = next[j];
            next[i] = (unsigned short)avail;
            son[j] = UNUSED;
            do {
                avail++;
            } while (son[avail] != UNUSED);
        }
        i++;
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
    dic_next = (unsigned short *)(mem_block + DIC_SIZE * 3);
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

static unsigned long compress_legacy(FILE *outf, const char *password,
                                     unsigned long source_len)
{
    FILE *saved_target = target_fp;
    unsigned int crc;
    int i, code, k, j, idx;

    target_fp = outf;
    out_pos = 0;
    out_bytes = 0;
    bitbuf = 0;
    bits = 0;
    ref_tagged = 0;
    ref_val = DIC_SIZE;
    ref_shifted = 0;
    ref_len = 0;
    cost_a = 0;
    cost_b = 0;
    code_len = 9;
    available = FST_CODE;
    in_pos = 0;
    in_len = 0;
    (void)fseek(source_fp, 0, SEEK_SET);

    if (encrypted && password != NULL) {
        for (i = 0; i < key_len; i++)
            key[i] = (unsigned char)password[i];
        veil = 0;
        for (i = 0; i < key_len; i++)
            veil ^= key[i];
        fog = 0;
        key_i = 0;
    }

    crc = encrypted ? crc16(key, key_len) : 0;
    write_byte(encrypted ? 2 : 0);
    write_byte((int)(crc & 0xff));
    write_byte((int)((crc >> 8) & 0xff));

    for (i = 0; i < FST_CODE; i++) {
        dic_son[i] = NIL;
        dic_next[i] = NIL;
    }

    code = read_byte();
    while (out_bytes < source_len) {
        k = read_byte();
        if (k == EOF)
            break;

        idx = (int)dic_son[code];
        j = NIL;
        while (idx != NIL) {
            if (dic_name[idx] == (unsigned char)k)
                break;
            j = idx;
            idx = (int)dic_next[idx];
        }
        if (idx != NIL) {
            code = idx;
            continue;
        }

        write_code(code);
        if (available < DIC_SIZE) {
            dic_name[available] = (unsigned char)k;
            dic_son[available] = NIL;
            dic_next[available] = NIL;
            if (j == NIL)
                dic_son[code] = (unsigned short)available;
            else
                dic_next[j] = (unsigned short)available;
            if (available == (1 << code_len))
                code_len++;
            available++;
        } else {
            shrink();
            cost_a = 0;
            cost_b = 0;
            while (available <= (1 << (code_len - 1)))
                code_len--;
        }
        code = k;
    }

    if (code != EOF)
        write_code(code);
    if (ref_val != DIC_SIZE) {
        if (!ref_tagged)
            write_bits(ref_val, ref_len);
        else
            write_bits(ref_val | (1 << ref_len), ref_len + 1);
    }
    if (bits != 0)
        write_bits(0, 8 - bits);
    flush_output();

    target_fp = saved_target;
    return out_bytes;
}

int main(int argc, char *argv[])
{
    int i;
    int ch;
    int argi = 1;
    const char *in_name;
    const char *out_name;
    const char *pass_name = NULL;
    unsigned long source_len = 0;
    unsigned int header_crc = 0;
    FILE *test_fp;
    unsigned long legacy_payload = 0;
    unsigned char *dname;
    unsigned short *dson, *dnext;
#ifdef JAM_ENHANCED
    int code;
    int k;
    int at_eof;
    int aborted = 0;
    int enhanced_mode = 0;
    int last_percent = 0;
    unsigned long source_read = 0;
    FILE *legacy_tmp = NULL;
    int legacy_candidate = 0;
#endif

#ifdef JAM_ENHANCED
    if (argc > 1 && strcmp(argv[1], "-e") == 0) {
        enhanced_mode = 1;
        argi = 2;
    }
    if ((argc - argi) != 2 && (argc - argi) != 3) {
        puts("small utility for file compression");
        puts("only 48kb memory needed");
        puts("by W. Jiang, " VERSION_TAG);
        puts("usage: jam [-e] file newfile [password]");
        printf("(use unjam " VERSION_TAG " to decompress)");
        return 1;
    }
#else
    if (argc != 3 && argc != 4) {
        puts("small utility for file compression");
        puts("only 48kb memory needed");
        puts("by W. Jiang, " VERSION_TAG);
        puts("usage: jam file newfile [password]");
        printf("(use unjam " VERSION_TAG " to decompress)");
        return 1;
    }
#endif
    in_name = argv[argi];
    out_name = argv[argi + 1];
    if ((argc - argi) == 3) {
        pass_name = argv[argi + 2];
        encrypted = 1;
        key_len = (int)strlen(pass_name);
    }

    if (!allocate_memory()) {
        puts("Fail to allocate memory.");
        return 1;
    }
    dname = dic_name;
    dson = dic_son;
    dnext = dic_next;

    if (encrypted) {
        for (i = 0; i < key_len; i++)
            key[i] = (unsigned char)pass_name[i];
        veil = 0;
        for (i = 0; i < key_len; i++)
            veil ^= key[i];
    }
    header_crc = encrypted ? crc16(key, key_len) : 0;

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

    source_fp = fopen(in_name, "rb");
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

    test_fp = fopen(out_name, "rb");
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

    target_fp = fopen(out_name, "wb");
    if (target_fp == NULL) {
        puts("Fail to open target file.");
        fclose(source_fp);
        free(mem_block);
        return 1;
    }

#ifdef JAM_ENHANCED
    if (!enhanced_mode) {
        printf("0%%");
        legacy_payload = compress_legacy(target_fp, pass_name, source_len);
        if (legacy_payload < source_len) {
            int percent;
            erase_progress(0);
            percent = calc_percent(legacy_payload, source_len);
            if (percent == 100)
                percent--;
            print_percent(percent);
            printf("%% packed out.");
            fclose(target_fp);
            fclose(source_fp);
            free(mem_block);
            return 0;
        }
        goto copy_fallback;
    }

    if (source_len <= 65536UL) {
        legacy_tmp = tmpfile();
        if (legacy_tmp != NULL) {
            legacy_payload = compress_legacy(legacy_tmp, pass_name, source_len);
            legacy_candidate = 1;
        }
    }
    if (encrypted) {
        for (i = 0; i < key_len; i++)
            key[i] = (unsigned char)pass_name[i];
        veil = 0;
        for (i = 0; i < key_len; i++)
            veil ^= key[i];
    }
    in_pos = 0;
    in_len = 0;
    out_pos = 0;
    (void)fseek(source_fp, 0, SEEK_SET);
    out_bytes = 0;
    fog = 0;
    key_i = 0;

    /* Header: enhanced flag byte, then CRC and 4-byte original length. */
    write_byte((encrypted ? 2 : 0) | 4);
    write_byte((int)(header_crc & 0xff));
    write_byte((int)((header_crc >> 8) & 0xff));
    write_byte((int)(source_len & 0xff));
    write_byte((int)((source_len >> 8) & 0xff));
    write_byte((int)((source_len >> 16) & 0xff));
    write_byte((int)((source_len >> 24) & 0xff));

    /* Clear dictionary and initialize the enhanced coder. */
    for (i = 0; i < FST_CODE; i++) {
        dson[i] = NIL;
        dnext[i] = NIL;
    }
    enh_encoder_init();

    printf("0%%");

    code = read_byte();
    if (code != EOF)
        source_read++;
    at_eof = (code == EOF);

    while (out_bytes + 4UL < source_len) {
        int idx;
        int j;

        k = read_byte();
        if (k == EOF) {
            at_eof = 1;
            break;
        }
        source_read++;

        idx = (int)dson[code];
        j = NIL;
        while (idx != NIL) {
            if (dname[idx] == (unsigned char)k)
                break;
            j = idx;
            idx = (int)dnext[idx];
        }

        if (idx != NIL) {
            code = idx;
            continue;
        }

        enh_encode_symbol(code, available);
        if (available < DIC_SIZE) {
            dname[available] = (unsigned char)k;
            dson[available] = NIL;
            dnext[available] = NIL;
            if (j == NIL)
                dson[code] = (unsigned short)available;
            else
                dnext[j] = (unsigned short)available;
            if (available == (1 << code_len))
                code_len++;
            available++;
        } else {
            shrink();
            while (available <= (1 << (code_len - 1)))
                code_len--;
            update_progress(source_read, source_len, &last_percent);
        }
        code = k;
    }

    if (!at_eof && out_bytes + 4UL >= source_len) {
        aborted = 1;
    } else {
        if (code != EOF)
            enh_encode_symbol(code, available);
        enh_ac_finish();
    }

    erase_progress(last_percent);

    {
        int enhanced_ok = (!aborted && out_bytes + 4UL < source_len);
        unsigned long enhanced_total = enhanced_ok
                                     ? (out_bytes + 7UL) : 0xFFFFFFFFUL;
        unsigned long legacy_total = 0xFFFFFFFFUL;
        int legacy_compressed = 0;

        if (legacy_candidate) {
            legacy_compressed = (legacy_payload < source_len);
            legacy_total = 3UL
                         + (legacy_compressed ? legacy_payload : source_len);
        }

        if (enhanced_ok && (!legacy_candidate || enhanced_total < legacy_total)) {
            int percent;
            if (legacy_tmp != NULL) {
                fclose(legacy_tmp);
                legacy_tmp = NULL;
            }
            flush_output();
            percent = calc_percent(out_bytes + 4UL, source_len);
            if (percent == 100)
                percent--;
            print_percent(percent);
            printf("%% packed out.");
            fclose(target_fp);
            fclose(source_fp);
            free(mem_block);
            return 0;
        }

        if (legacy_candidate && legacy_compressed) {
            int percent;
            if (legacy_tmp != NULL) {
                fclose(target_fp);
                target_fp = fopen(out_name, "wb");
                if (target_fp == NULL) {
                    puts("Fail to open target file.");
                    fclose(legacy_tmp);
                    fclose(source_fp);
                    free(mem_block);
                    return 1;
                }
                rewind(legacy_tmp);
                while ((ch = fgetc(legacy_tmp)) != EOF)
                    fputc(ch, target_fp);
                fclose(legacy_tmp);
                legacy_tmp = NULL;
            }
            percent = calc_percent(legacy_payload, source_len);
            if (percent == 100)
                percent--;
            print_percent(percent);
            printf("%% packed out.");
            fclose(target_fp);
            fclose(source_fp);
            free(mem_block);
            return 0;
        }

        if (legacy_tmp != NULL) {
            fclose(legacy_tmp);
            legacy_tmp = NULL;
        }
    }
#else
    printf("0%%");
    legacy_payload = compress_legacy(target_fp, pass_name, source_len);
    if (legacy_payload < source_len) {
        int percent;
        erase_progress(0);
        percent = calc_percent(legacy_payload, source_len);
        if (percent == 100)
            percent--;
        print_percent(percent);
        printf("%% packed out.");
        fclose(target_fp);
        fclose(source_fp);
        free(mem_block);
        return 0;
    }
    goto copy_fallback;
#endif

copy_fallback:
    /* Compressed output was not smaller: rewrite target as a copy. */
    printf("Copying ...");
    fclose(target_fp);
    target_fp = fopen(out_name, "wb");
    if (target_fp == NULL) {
        puts("Fail to open target file.");
        fclose(source_fp);
        free(mem_block);
        return 1;
    }

    in_pos = 0;
    in_len = 0;
    out_pos = 0;
    (void)fseek(source_fp, 0, SEEK_SET);

    if (encrypted) {
        for (i = 0; i < key_len; i++)
            key[i] = (unsigned char)pass_name[i];
        fog = 0;
        key_i = 0;
    }

    write_byte((encrypted ? 2 : 0) | 1);
    write_byte((int)(header_crc & 0xff));
    write_byte((int)((header_crc >> 8) & 0xff));

    for (;;) {
        unsigned char c;
        int v = read_byte();
        if (v == EOF)
            break;
        c = (unsigned char)v;
        if (encrypted)
            write_byte((int)encrypt_byte(c));
        else
            write_byte((int)c);
    }
    flush_output();

    for (i = 0; i < 11; i++)
        putchar('\b');
    printf("File incompressible.");

    fclose(target_fp);
    fclose(source_fp);
    free(mem_block);
    return 0;
}

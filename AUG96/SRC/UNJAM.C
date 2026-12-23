/*
 * JAM/UNJAM Aug/96 - UNJAM decompressor.
 *
 * Reconstructed from AUG96/LST/UNJAM.lst and ported to portable C
 * suitable for Microsoft Visual C++ 6.0 (Win32 console application).
 *
 * Handles the Aug/96 header, copy flag, XOR-style encryption and the
 * adaptive code/complement selection used by the Aug/96 encoder.
 *
 * When compiled with JAM_ENHANCED, also decodes the enhanced format
 * extension (header flag bit 0x04): 4-byte original length followed by an
 * adaptive arithmetic-coded LZ78 code stream.  Original May/96 and Aug/96
 * streams remain supported in both builds.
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

static unsigned char  *dic_name;
static unsigned short *dic_son;
static unsigned short *dic_dad;
static unsigned char  *key;
static unsigned char  *in_buf;
static unsigned char  *out_buf;
static unsigned char phrase_buf[DIC_SIZE];
#ifdef JAM_ENHANCED
static int phrase_len = 0;
#endif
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

#ifdef JAM_ENHANCED
/* Adaptive arithmetic model and decoder for the enhanced format. */
static unsigned short enh_freq[DIC_SIZE];
static unsigned long enh_tree[DIC_SIZE + 1];
static unsigned long enh_seen_tree[DIC_SIZE + 1];
static unsigned long enh_total = 0;
static int enh_distinct = 0;
static int enh_range = 0;
static unsigned long ac_dec_low = 0;
static unsigned long ac_dec_high = 0xFFFFFFFFUL;
static unsigned long ac_dec_value = 0;
static int dec_curbyte = 0;
static int dec_bitsleft = 0;
#endif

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

#ifdef JAM_ENHANCED
static int enh_read_payload_byte(void)
{
    int c = read_in_byte();
    if (c == EOF)
        return EOF;
    if (encrypted)
        c = (int)decrypt_byte((unsigned char)c);
    return c;
}

static int enh_get_bit(void)
{
    int bit;

    if (dec_bitsleft == 0) {
        int c = enh_read_payload_byte();
        dec_curbyte = (c == EOF) ? 0 : c;
        dec_bitsleft = 8;
    }
    bit = (dec_curbyte >> 7) & 1;
    dec_curbyte = (dec_curbyte << 1) & 0xff;
    dec_bitsleft--;
    return bit;
}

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

static int enh_tree_find(unsigned long target, unsigned long *cum_low)
{
    int pos = 0;
    int bit = DIC_SIZE;
    unsigned long sum = 0;

    for (; bit > 0; bit >>= 1) {
        int next = pos + bit;
        if (next <= DIC_SIZE && sum + enh_tree[next] <= target) {
            pos = next;
            sum += enh_tree[next];
        }
    }
    *cum_low = sum;
    return pos;
}

static int enh_find_unseen(unsigned long rank, int range)
{
    int lo = 0;
    int hi = range - 1;

    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        unsigned long seen_up_to = enh_seen_sum(mid + 1);
        unsigned long unseen_up_to = (unsigned long)(mid + 1) - seen_up_to;
        if (unseen_up_to > rank)
            hi = mid;
        else
            lo = mid + 1;
    }
    return lo;
}

static unsigned long enh_ac_get(unsigned long total)
{
    jam_u64 range = (jam_u64)ac_dec_high - (jam_u64)ac_dec_low + 1;
    jam_u64 scaled = ((((jam_u64)(ac_dec_value - ac_dec_low) + 1) * total)
                      - 1) / range;
    return (unsigned long)scaled;
}

static void enh_ac_update(unsigned long cum_low, unsigned long cum_high,
                          unsigned long total)
{
    jam_u64 range = (jam_u64)ac_dec_high - (jam_u64)ac_dec_low + 1;

    ac_dec_high = ac_dec_low
                + (unsigned long)((range * cum_high) / total) - 1;
    ac_dec_low = ac_dec_low
               + (unsigned long)((range * cum_low) / total);

    for (;;) {
        if (ac_dec_high < 0x80000000UL) {
            /* no adjustment needed */
        } else if (ac_dec_low >= 0x80000000UL) {
            ac_dec_value -= 0x80000000UL;
            ac_dec_low -= 0x80000000UL;
            ac_dec_high -= 0x80000000UL;
        } else if (ac_dec_low >= 0x40000000UL && ac_dec_high < 0xC0000000UL) {
            ac_dec_value -= 0x40000000UL;
            ac_dec_low -= 0x40000000UL;
            ac_dec_high -= 0x40000000UL;
        } else {
            break;
        }
        ac_dec_low <<= 1;
        ac_dec_high = (ac_dec_high << 1) | 1UL;
        ac_dec_value = (ac_dec_value << 1) | (unsigned long)enh_get_bit();
    }
}

static void enh_decoder_init(void)
{
    int i;

    memset(enh_freq, 0, sizeof(enh_freq));
    memset(enh_tree, 0, sizeof(enh_tree));
    memset(enh_seen_tree, 0, sizeof(enh_seen_tree));
    enh_total = 0;
    enh_distinct = 0;
    enh_range = 0;
    ac_dec_low = 0;
    ac_dec_high = 0xFFFFFFFFUL;
    ac_dec_value = 0;
    dec_curbyte = 0;
    dec_bitsleft = 0;
    for (i = 0; i < 32; i++)
        ac_dec_value = (ac_dec_value << 1) | (unsigned long)enh_get_bit();
}

static int enh_decode_symbol(void)
{
    int range = available + 1;
    unsigned long unseen;
    unsigned long total_mass;
    unsigned long scaled;
    int sym;

    enh_model_set_range(range);
    unseen = (unsigned long)(range - enh_distinct);
    total_mass = enh_total + unseen;
    scaled = enh_ac_get(total_mass);

    if (scaled >= enh_total) {
        unsigned long rank;
        enh_ac_update(enh_total, total_mass, total_mass);
        rank = enh_ac_get(unseen);
        enh_ac_update(rank, rank + 1UL, unseen);
        sym = enh_find_unseen(rank, range);
        enh_model_update(sym, 1);
    } else {
        unsigned long cum_low;
        sym = enh_tree_find(scaled, &cum_low);
        enh_ac_update(cum_low, cum_low + enh_freq[sym], total_mass);
        enh_model_update(sym, 0);
    }
    return sym;
}

#endif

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
#ifdef JAM_ENHANCED
    phrase_len = DIC_SIZE - pos;
    write_out_data(phrase_buf + pos, phrase_len);
#else
    write_out_data(phrase_buf + pos, DIC_SIZE - pos);
#endif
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
#ifdef JAM_ENHANCED
    int enhanced;
    unsigned long original_len = 0;
    unsigned long out_total = 0;
#endif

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
#ifdef JAM_ENHANCED
    if (flag == EOF || (flag & 0xF8) != 0) {
#else
    if (flag == EOF || (flag & 0xFC) != 0) {
#endif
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
#ifdef JAM_ENHANCED
    if (flag & 4) {
        for (i = 0; i < 4; i++) {
            int b = read_in_byte();
            original_len |= ((unsigned long)(unsigned char)b) << (8 * i);
        }
    }
#endif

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

#ifdef JAM_ENHANCED
    enhanced = (flag & 4) ? 1 : 0;
#endif

    /* Clear the dictionary. */
    for (i = 0; i < FST_CODE; i++) {
        dic_name[i] = (unsigned char)i;
        dic_son[i] = NIL;
        dic_dad[i] = NIL;
    }

    printf("0%%");
#ifdef JAM_ENHANCED
    if (enhanced)
        enh_decoder_init();
#endif

    for (;;) {
        unsigned char c;

#ifdef JAM_ENHANCED
        if (enhanced) {
            int sym = enh_decode_symbol();
            code = sym;
            if (code == NIL || code > available)
                break;
        } else
#endif
        {
            code = read_code();
            if (code == EOF || code == NIL || code > available)
                break;
        }

        if (code < available || old_code == NIL) {
            c = write_string(code);
#ifdef JAM_ENHANCED
            if (enhanced)
                out_total += (unsigned long)phrase_len;
#endif
        } else {
            c = write_string(old_code);
            write_out_byte((int)c);
#ifdef JAM_ENHANCED
            if (enhanced)
                out_total += (unsigned long)phrase_len + 1UL;
#endif
        }
#ifdef JAM_ENHANCED
        if (enhanced && out_total >= original_len) {
            code = (out_total == original_len) ? EOF : NIL;
            break;
        }
#endif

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

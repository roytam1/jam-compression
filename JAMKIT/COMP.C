/* Example program, see jamkit.doc for detail.
 * Ported to strict C suitable for Microsoft Visual C++ 6.0.
 */

#include <stdio.h>
#define bufsize 16384

int reset_jam(void);
int dump_data(unsigned char *data_buf, int length);
int get_code(unsigned char *code_buf, int buf_size,
             int *code_size, int *exhausted);
int end_jam(unsigned char *code_buf, int *code_size);

static void error(int i)
{
   printf("\rerror: ");
   switch (i)
   { case 1: printf("jam not initiated"); break;
     case 3: printf("fail to allocate memory"); break;
     case 5: printf("jam not closed"); break;
     case 7: printf("data not exhausted"); break;
     default: printf("unknown error"); break;
   }
}

int main(int argc, char *argv[])
{
   FILE  *f1, *f2;
   unsigned char buf_in[bufsize], buf_out[bufsize];
   int i, cnt, cnt2;
   long len1 = 0, len2 = 0;

   if (argc != 3) return 0;
   f1 = fopen(argv[1], "rb"); if (f1 == NULL) return 0;
   f2 = fopen(argv[2], "wb");
   if (f2 == NULL) { fclose(f1); return 0; }
   i = reset_jam();
   if (i != 0) { error(i); fclose(f1); fclose(f2); return 1; }

   while (1)
   { cnt = (int)fread(buf_in, 1, bufsize, f1);
     if (cnt <= 0) break;
     len1 += cnt;
     printf("\r%ld", len1);
     i = dump_data(buf_in, cnt);
     if (i != 0) { error(i); fclose(f1); fclose(f2); return 1; }
     while (1)
     { i = get_code(buf_out, bufsize, &cnt, &cnt2);
       if (i != 0) { error(i); fclose(f1); fclose(f2); return 1; }
       if (cnt > 0)
          fwrite(buf_out, 1, (size_t)cnt, f2);
       len2 += cnt;
       if (cnt < bufsize) break;
     }
   }
   i = end_jam(buf_out, &cnt);
   if (i != 0) { error(i); fclose(f1); fclose(f2); return 1; }
   if (cnt > 0)
      fwrite(buf_out, 1, (size_t)cnt, f2);
   len2 += cnt;
   fclose(f1);
   fclose(f2);
   if (len2 >= len1) { printf("\rfile incompressable"); return 0; }
   printf("\r%d%% packed out", (int)((len1 - len2) * 100 / len1));
   return 0;
}

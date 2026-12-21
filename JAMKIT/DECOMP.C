/* Example program, see jamkit.doc for detail.
 * Ported to strict C suitable for Microsoft Visual C++ 6.0.
 */

#include <stdio.h>
#define bufsize 16384

int reset_unjam(void);
int dump_code(unsigned char *code_buf, int length);
int get_data(unsigned char *data_buf, int buf_size,
             int *data_size, int *exhausted);
int end_unjam(void);

static void error(int i)
{
   printf("error: ");
   switch (i)
   { case 2: printf("unjam not initiated"); break;
     case 3: printf("fail to allocate memory"); break;
     case 4: printf("bad code"); break;
     case 6: printf("unjam not closed"); break;
     case 8: printf("code not exhausted"); break;
     default: printf("unknown error"); break;
   }
}

int main(int argc, char *argv[])
{
   FILE  *f1, *f2;
   unsigned char buf_in[bufsize], buf_out[bufsize];
   int i, cnt, cnt2;
   long len = 0;

   if (argc != 3) return 0;
   f1 = fopen(argv[1], "rb"); if (f1 == NULL) return 0;
   f2 = fopen(argv[2], "wb");
   if (f2 == NULL) { fclose(f1); return 0; }
   i = reset_unjam();
   if (i != 0) { error(i); fclose(f1); fclose(f2); return 1; }

   while (1)
   { cnt = (int)fread(buf_in, 1, bufsize, f1);
     if (cnt <= 0) break;
     i = dump_code(buf_in, cnt);
     if (i != 0) { error(i); fclose(f1); fclose(f2); return 1; }
     while (1)
     { i = get_data(buf_out, bufsize, &cnt, &cnt2);
       if (i != 0) { error(i); fclose(f1); fclose(f2); return 1; }
       if (cnt > 0)
          fwrite(buf_out, 1, (size_t)cnt, f2);
       len += cnt;
       if (cnt < bufsize) break;
     }
     printf("\r%ld", len);
   }
   i = end_unjam();
   if (i != 0) { error(i); fclose(f1); fclose(f2); return 1; }
   fclose(f1);
   fclose(f2);
   printf("\rfile recovered");
   return 0;
}

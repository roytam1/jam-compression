/* Example program, see jamkit.doc for detail */

#include <stdio.h>
#define bufsize 16384

void error(int i)
{ printf("error: ");
  switch (i)
  { case 2: printf("unjam not initiated"); break;
    case 3: printf("fail to allocate memory"); break;
    case 4: printf("bad code"); break;
    case 6: printf("unjam not closed"); break;
    case 8: printf("code not exhausted"); break;
  }
  return;
}

main(int argc, char *argv[])
{
   FILE  *f1, *f2;
   unsigned char buf_in[bufsize], buf_out[bufsize];
   int i, cnt, cnt2;
   long len=0;

   if (argc!=3) return;
   f1 = fopen(argv[1], "rb"); if (f1==NULL) return;
   f2 = fopen(argv[2], "wb"); if (f2==NULL) { fclose(f1); return; }
   i=reset_unjam(); if (i!=0) { error(i); return; }

   while (1)
   { cnt=fread(buf_in, 1, bufsize, f1); if (cnt<=0) break;
     i=dump_code(buf_in, cnt);
     if (i!=0) { error(i); return; }
     while (1)
     { i=get_data(buf_out, bufsize, &cnt, &cnt2);
       if (i!=0) { error(i); return; }
       fwrite(buf_out, 1, cnt, f2);
       len+=cnt;
       if (cnt<bufsize) break;
     }
     printf("\r%ld", len);
   }
   i=end_unjam();
   if (i!=0) { error(i); return; }
   fclose(f1);  fclose(f2); printf("\rfile recovered"); return;
}

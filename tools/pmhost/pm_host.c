// Host-side test harness for the PokeMini core: run a .min for N frames, print timing and an ASCII screen.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "PokeMini.h"
#include "Hardware.h"
#include "Joystick.h"
#include "MinxAudio.h"
#include "MinxLCD.h"
#include "CommandLine.h"
#include "Video.h"
#include "Video_x1.h"

static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec*1e-9;}
static uint8_t *slurp(const char*p,long*n){FILE*f=fopen(p,"rb");if(!f){perror(p);exit(1);}fseek(f,0,2);*n=ftell(f);rewind(f);uint8_t*b=malloc(*n);fread(b,1,*n,f);fclose(f);return b;}
static void dump(void){
  static const char sh[]=" .:-=+*#%@";
  for(int y=0;y<64;y+=2){for(int x=0;x<96;x++){int v=(LCDPixelsA[y*96+x]+LCDPixelsA[(y+1)*96+x])/2;putchar(sh[v*9/255]);}putchar('\n');}
}
int main(int argc,char**argv){
  if(argc<3){fprintf(stderr,"usage: %s rom.min bios.min [frames] [presses]\n",argv[0]);return 1;}
  int frames=argc>3?atoi(argv[3]):600;
  CommandLineInit();
  CommandLine.forcefreebios=0; CommandLine.eeprom_share=0; CommandLine.updatertc=2;
  CommandLine.synccycles=16; CommandLine.sound=MINX_AUDIO_GENERATED; CommandLine.piezofilter=1;
  CommandLine.lcdmode=0; CommandLine.lcdcontrast=64; CommandLine.lcdbright=0;
  if(!PokeMini_Create(0,4096)){puts("create failed");return 1;}
  PokeMini_SetVideo((TPokeMini_VideoSpec*)&PokeMini_Video1x1,16,0,0);
  PokeMini_ApplyChanges();
  MinxAudio_ChangeEngine(CommandLine.sound);
  long n; uint8_t*rom=slurp(argv[1],&n);
  PokeMini_NewMIN(n); memcpy(PM_ROM,rom,n);
  long bn; uint8_t*bios=slurp(argv[2],&bn); memcpy(PM_BIOS,bios,4096); PokeMini_FreeBIOS=0;
  MinxIO_FormatEEPROM();
  PokeMini_Reset(0);
  int16_t abuf[2048]; long samples=0;
  double t0=now(), worst=0;
  for(int f=0;f<frames;f++){
    int a = (f%120)>100;    // tap A now and then to get past title screens
    JoystickButtonsEvent(1,a);
    double s=now(); PokeMini_EmulateFrame(); double d=now()-s; if(d>worst)worst=d;
    MinxAudio_GetSamplesS16Ch(abuf, MINX_AUDIOFREQ/72, 1); samples+=MINX_AUDIOFREQ/72;
  }
  double t=now()-t0;
  printf("%d frames in %.3f s: %.0f fps host (avg %.1f us, worst %.1f us); audio %ld samples (%.0f/frame)\n",frames,t,frames/t,t/frames*1e6,worst*1e6,samples,(double)samples/frames);
  dump();
  return 0;
}

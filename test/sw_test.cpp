#include "status/stack_watch.h"
#include "status/status_format.h"
#include <cassert>
#include <cstdio>
#include <cstring>
uint32_t g_hwm[4]={0,0,0,0}; uint32_t g_ms=0; FakeSerial Serial;
int main(){
  assert(StackWatch::add("loop",nullptr,3052)); assert(StackWatch::add("wheel",(TaskHandle_t)1,2560)); assert(StackWatch::add("mon",(TaskHandle_t)2,1024)); assert(!StackWatch::add("bad",(TaskHandle_t)3,0));
  g_hwm[0]=1500; g_hwm[1]=2000; g_hwm[2]=900; const char* n=(const char*)1; assert(StackWatch::scan(10,&n)==0 && n==nullptr);
  g_hwm[2]=100; assert(StackWatch::scan(10,&n)==1 && !strcmp(n,"mon"));        // 100 of 1024 bytes free = 9.8 %
  g_hwm[1]=256; g_hwm[0]=300; assert(StackWatch::scan()==3);                    // 256 of 2560 = exactly 10 % counts
  char b[128]; HwStatus s; s.bat=74; s.chg=0; s.eta_s=13200; s.have_heap=true; s.heap=123456; s.stk=3; s.st="warn";
  assert(format_hw_status(b,sizeof b,s)>0 && !strcmp(b,"(MSG, [HW:bat=74,chg=0,eta=13200,st=warn,heap=123456,stk=3])"));
  puts("stackwatch+status ok"); }

#include "../src/status/status_format.h"
#include <cstdio>
#include <cstring>
#include <cassert>
int main(){
  char b[160]; HwStatus s; s.bat=74; s.chg=0; s.eta_s=13200; s.have_heap=true; s.heap=123456; s.stk=0; s.st="ok";
  size_t n=format_hw_status(b,sizeof b,s); puts(b);
  assert(!strcmp(b,"(MSG, [HW:bat=74,chg=0,eta=13200,st=ok,heap=123456,stk=0])")); assert(n==strlen(b));
  HwStatus t; t.eta_s=INFINITY; t.st="warn"; format_hw_status(b,sizeof b,t); puts(b);
  assert(!strcmp(b,"(MSG, [HW:st=warn])"));
  HwStatus u; u.bat=150; u.eta_s=NAN; u.st="bogus"; u.stk=2; format_hw_status(b,sizeof b,u); puts(b);
  assert(!strcmp(b,"(MSG, [HW:bat=100,st=ok,stk=2])"));
  char tiny[20]; assert(format_hw_status(tiny,sizeof tiny,s)==0);
  puts("status ok"); }

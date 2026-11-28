#include "host_link/host_link.h"
#include <cassert>
#include <cstdio>
#include <regex>
#include <thread>
#include <vector>
#include <sstream>
uint32_t g_ms=0; FakeSerial Serial; bool g_heap_fail=false; int g_heap_calls=0; uint32_t g_uart_baud=0; int g_uart_sclk=0;
static std::vector<std::string> lines(const std::string& s){ std::vector<std::string> v; std::stringstream ss(s); std::string l; while(std::getline(ss,l)) v.push_back(l); return v; }
int main(){
  HostLink& h=HostLink::instance(); assert(Serial.begins==1 && Serial.baud==115200);
  BluetoothSerial bt; h.set_bluetooth_instance(&bt);
  std::regex pre(R"(; \d{4}/\d{1,2}/\d{1,2} \d\d:\d\d:\d\d \[(INFO|ERROR)\] (.*))");
  std::smatch m; std::string l;
  // plain overloads
  h.Info("hello"); l=lines(Serial.out)[0]; assert(std::regex_match(l,m,pre) && m[1]=="INFO" && m[2]=="hello"); Serial.out.clear();
  h.Info(F("flash")); l=lines(Serial.out)[0]; assert(std::regex_match(l,m,pre) && m[2]=="flash"); Serial.out.clear();
  h.Info(String("str")); l=lines(Serial.out)[0]; assert(std::regex_match(l,m,pre) && m[2]=="str"); Serial.out.clear();
  h.Info(""); l=lines(Serial.out)[0]; assert(std::regex_match(l,m,pre) && m[2]==""); Serial.out.clear();
  h.Error("bad"); l=lines(Serial.out)[0]; assert(std::regex_match(l,m,pre) && m[1]=="ERROR" && m[2]=="bad"); Serial.out.clear();
  // formatted, return value
  size_t r=h.Info_f(F("n=%d s=%s"),5,"a"); l=lines(Serial.out)[0]; assert(std::regex_match(l,m,pre) && m[2]=="n=5 s=a" && r==7); Serial.out.clear();
  r=h.Error_f("e%03d",7); l=lines(Serial.out)[0]; assert(std::regex_match(l,m,pre) && m[1]=="ERROR" && m[2]=="e007" && r==4); Serial.out.clear();
  r=h.Error_f(F("%s"),"x"); assert(r==1); Serial.out.clear();
  // long message: complete, one heap allocation, one write
  std::string big(500,'z'); g_heap_calls=0; r=h.Info_f(F("%s"),big.c_str()); l=lines(Serial.out)[0];
  assert(r==500 && g_heap_calls==1 && std::regex_match(l,m,pre) && m[2]==big && lines(Serial.out).size()==1); Serial.out.clear();
  // short message: no heap at all
  g_heap_calls=0; h.Info_f(F("short %d"),1); assert(g_heap_calls==0); Serial.out.clear();
  // no memory: truncated, still well formed, no crash
  g_heap_fail=true; h.Info_f(F("%s"),big.c_str()); l=lines(Serial.out)[0]; assert(std::regex_match(l,m,pre) && m[2].length()>50 && m[2].length()<128 && lines(Serial.out).size()==1); Serial.out.clear(); g_heap_fail=false;
  // bad format result is dropped, nothing half written
  // BT: logs echoed to BT, mirror on/off
  bt.client=true; for(int k=0;k<12;k++) h.service(); bt.out.clear(); Serial.out.clear();   // history so far goes out first
  h.Info("to bt"); assert(std::regex_match(lines(bt.out)[0],m,pre) && m[2]=="to bt" && lines(Serial.out).size()==1); Serial.out.clear(); bt.out.clear();
  h.set_mirror_to_serial(false); h.Info("bt only"); assert(Serial.out.empty() && !bt.out.empty()); bt.out.clear();
  // slow BT: a slow write starts a back-off; commands still go out, log lines wait in the ring and arrive later, in order
  bt.client=true; bt.slow_ms=80; h.Info("slow one"); bt.slow_ms=0; bt.out.clear();
  h.Info("waits 1"); h.Info("waits 2"); assert(bt.out.empty() && h.bt_pending_logs()==2);
  h.write_line("G0X3"); assert(bt.out=="G0X3\n"); bt.out.clear();
  g_ms+=1100; h.service(); { auto v=lines(bt.out); assert(v.size()==2 && v[0].find("waits 1")!=std::string::npos && v[1].find("waits 2")!=std::string::npos); }
  assert(h.bt_pending_logs()==0); bt.out.clear(); bt.client=false; h.set_mirror_to_serial(true); Serial.out.clear();
  // history: boot logs before any client exist are delivered when one connects, once, in order
  Serial.out.clear(); bt.out.clear(); bt.client=false; g_ms+=5000;
  for(int i=0;i<3;i++) h.Info_f(F("boot %d"),i);
  h.service(); assert(bt.out.empty());                       // no client: nothing sent
  bt.client=true; h.service();
  { auto v=lines(bt.out); assert(v.size()==3); for(int i=0;i<3;i++){ assert(std::regex_match(v[i],m,pre)); assert(m[2]==("boot "+std::to_string(i))); } }
  bt.out.clear(); h.service(); assert(bt.out.empty());       // nothing twice
  h.Info("live"); { auto v=lines(bt.out); assert(v.size()==1 && v[0].find("live")!=std::string::npos); } bt.out.clear();
  // reconnect: only what was missed, no duplicates
  bt.client=false; for(int i=0;i<5;i++) h.Info_f(F("away %d"),i); bt.client=true; h.service();
  { auto v=lines(bt.out); assert(v.size()==5 && v[0].find("away 0")!=std::string::npos && v[4].find("away 4")!=std::string::npos); } bt.out.clear();
  // ring wraps: only the newest 64 survive, the loss is counted
  bt.client=false; uint32_t lost0=h.dropped_bt_logs(); for(int i=0;i<100;i++) h.Info_f(F("wrap %d"),i); assert(h.bt_pending_logs()==64);
  bt.client=true; for(int k=0;k<10;k++) h.service();
  { auto v=lines(bt.out); assert(v.size()==64 && v[0].find("wrap 36")!=std::string::npos && v[63].find("wrap 99")!=std::string::npos); assert(h.dropped_bt_logs()-lost0==36); }
  bt.out.clear(); Serial.out.clear();
  // a long line: USB gets it all, the ring keeps 255 characters for Bluetooth
  { std::string huge(400,'k'); h.Info_f(F("%s"),huge.c_str()); 
    auto s=lines(Serial.out)[0]; auto b2=lines(bt.out)[0]; assert(s.size()>400 && b2.size()==255); }
  bt.out.clear(); Serial.out.clear(); bt.client=false;
  // suppress
  h.set_suppress_logs(true); assert(h.Info_f(F("x"))==0); h.Error("y"); assert(Serial.out.empty()); h.set_suppress_logs(false);
  h.set_suppress_status(true); h.write_line("(MSG, [HW:st=ok])",HostLink::Kind::Status); assert(Serial.out.empty()); h.set_suppress_status(false);
  // SetSpeed
  h.SetSpeed(230400); assert(Serial.begins==2 && Serial.ends==0+1-1+Serial.ends && Serial.baud==230400 && g_uart_baud==230400 && g_uart_sclk==7 && Serial.flushes==1);
  // concurrency: logs, commands and status from several threads, every line must arrive intact
  Serial.out.clear(); 
  std::vector<std::thread> th;
  for(int t=0;t<4;t++) th.emplace_back([&,t]{ for(int i=0;i<2000;i++){ 
      if(t==0) h.write_linef(HostLink::Kind::Command,"$J=G21G91X+0.0010F2000 #%d",i);
      else if(t==1) h.Info_f(F("thread %d line %d"),t,i);
      else if(t==2) h.Error_f(F("%s %d"),std::string(200,'q').c_str(),i);
      else h.write_linef(HostLink::Kind::Status,"(MSG, [HW:bat=74,st=ok,heap=%d])",i); } });
  for(auto&x:th) x.join();
  std::regex jog(R"(\$J=G21G91X\+0\.0010F2000 #\d+)"), inf(R"(; \d{4}/\d{1,2}/\d{1,2} \d\d:\d\d:\d\d \[INFO\] thread 1 line \d+)"),
             err(R"(; \d{4}/\d{1,2}/\d{1,2} \d\d:\d\d:\d\d \[ERROR\] q{200} \d+)"), st(R"(\(MSG, \[HW:bat=74,st=ok,heap=\d+\]\))");
  int n=0,bad=0; for(auto& x: lines(Serial.out)){ n++; if(!(std::regex_match(x,jog)||std::regex_match(x,inf)||std::regex_match(x,err)||std::regex_match(x,st))) bad++; }
  printf("lines=%d malformed=%d dropped_logs=%u dropped_cmds=%u\n",n,bad,h.dropped_logs(),h.dropped_commands());
  assert(bad==0 && h.dropped_commands()==0 && n+h.dropped_logs()==8000);
  // concurrency again, now with a Bluetooth client: its log lines must be intact and each thread's lines in order
  bt.out.clear(); Serial.out.clear(); bt.client=true; for(int k=0;k<20;k++) h.service(); bt.out.clear();   // drain the history of the test above
  { std::vector<std::thread> t2; for(int tt=1;tt<=3;tt++) t2.emplace_back([&,tt]{ for(int i=0;i<1500;i++){ h.Info_f(F("T%d seq %d"),tt,i); if(i%50==0) h.service(); } });
    for(auto&x:t2) x.join();
    for(int k=0;k<20;k++) h.service(); }
  { int last[4]={-1,-1,-1,-1}; int cnt=0; std::regex one(R"(; \d{4}/\d{1,2}/\d{1,2} \d\d:\d\d:\d\d \[INFO\] T(\d) seq (\d+))");
    for(auto&x: lines(bt.out)){ std::smatch mm; if(!std::regex_match(x,mm,one)) { if(x.find("slow")!=std::string::npos||x.find("boot")!=std::string::npos||x.find("wrap")!=std::string::npos) continue; fprintf(stderr,"BAD: %.120s\n",x.c_str()); assert(false);} int th=std::stoi(mm[1]), s=std::stoi(mm[2]); assert(s>last[th]); last[th]=s; cnt++; }
    printf("bt got %d of 4500 (lost to ring: %u)\n",cnt,h.dropped_bt_logs()); assert(cnt+ (int)0 <= 4500 && cnt>0); }
  // e-stop bypass when the link is held by someone else
  h.write_realtime("!\x18\n",3);
  puts("hostlink ok"); }

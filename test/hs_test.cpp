// Host-side test of parse_host_status. Build: g++ -std=c++17 -Wall -o hs_test test/hs_test.cpp src/host_link/host_status.cpp && ./hs_test
#include "../src/host_link/host_status.h"
#include <cstdio>
#include <cstring>
#include <cmath>
int fails=0;
#define CHK(c) do{ if(!(c)){ printf("FAIL line %d: %s\n",__LINE__,#c); fails++; } }while(0)
int main(){
  HostStatus s;
  CHK(parse_host_status("<Idle|MPos:1.000,-2.500,3.000|WPos:0.000,-2.500,-1.250|FS:0,0>",s));
  CHK(!strcmp(s.state,"Idle")&&s.has_wpos&&s.has_mpos&&s.has_feed);
  CHK(fabsf(s.wpos[2]+1.25f)<1e-6&&fabsf(s.mpos[0]-1)<1e-6);
  CHK(parse_host_status("<Hold:0|WPos:1,2,3>",s)&&!strcmp(s.state,"Hold:0")&&s.has_wpos&&!s.has_mpos&&!s.has_feed);
  CHK(parse_host_status("<Disconnected>",s)&&s.disconnected&&!s.has_wpos);
  CHK(parse_host_status("<Run|WPos:1.0,2.0,3.0|Bf:15,127|FS:500,0|Ov:100,100,100>",s)&&s.has_wpos&&s.feed==500);
  CHK(parse_host_status("<Idle|WPos:1.0,2.0>",s)&&!s.has_wpos);          // incomplete triple
  CHK(parse_host_status("<Idle|WPos:a,b,c>",s)&&!s.has_wpos);
  CHK(parse_host_status("<Idle|WPos:1,2,3\r",s)==false);                  // no closing '>'
  CHK(!parse_host_status("PONG",s));
  CHK(!parse_host_status("ERR:CNCJS_NOT_READY",s));
  CHK(!parse_host_status("<>",s));
  CHK(!parse_host_status("; <Idle>",s));
  CHK(!parse_host_status("",s)); CHK(!parse_host_status(nullptr,s));
  CHK(parse_host_status("<AVeryLongStateNameThatDoesNotFit|WPos:1,2,3>",s)&&strlen(s.state)==15&&s.has_wpos);
  CHK(parse_host_status("<Idle|WPos:-0.000,0.000,0.000>",s)&&s.has_wpos);
  // accessory state
  CHK(parse_host_status("<Idle|WPos:1,2,3|FS:0,0>",s)&&!s.has_accessory&&!s.spindle_on);
  CHK(parse_host_status("<Idle|WPos:1,2,3|FS:0,0|A:>",s)&&s.has_accessory&&!s.spindle_on);
  CHK(parse_host_status("<Run|WPos:1,2,3|FS:0,0|A:S>",s)&&s.has_accessory&&s.spindle_on);
  CHK(parse_host_status("<Run|A:CF>",s)&&s.has_accessory&&s.spindle_on);
  CHK(parse_host_status("<Run|A:FM>",s)&&s.has_accessory&&!s.spindle_on);
  CHK(parse_host_status("<Idle|A:S|WPos:1,2,3>",s)&&s.spindle_on&&s.has_wpos);
  CHK(parse_host_status("<Disconnected>",s)&&!s.has_accessory);
  // gcode_has_m
  CHK(gcode_has_m("M3 S6000 ; Start the spindle",3,4)&&gcode_has_m("m03",3,4)&&gcode_has_m("G0 Z5 M4 S100",3,4));
  CHK(gcode_has_m("M5; Stop the spindle",5)&&gcode_has_m("M05",5)&&gcode_has_m("G0Z5M3",3,4));
  CHK(!gcode_has_m("M30",3,4)&&!gcode_has_m("M5",3,4)&&!gcode_has_m("M3",5)&&!gcode_has_m("G1 X3",3,4));
  CHK(!gcode_has_m("; M3",3,4)&&!gcode_has_m("G0 (M3 off) X1",3,4)&&gcode_has_m("(x) M3",3,4)&&!gcode_has_m(nullptr,3)&&!gcode_has_m("M",3));
  printf(fails?"FAILED %d\n":"ok\n",fails); return fails;
}

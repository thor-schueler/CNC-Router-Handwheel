#include "host_link/host_link.h"
#include <cassert>
#include <cstdio>
uint32_t g_ms=0; FakeSerial Serial; bool g_heap_fail=true; int g_heap_calls=0; uint32_t g_uart_baud=0; int g_uart_sclk=0;
int main(){ // no memory for the ring at all: logs go to Bluetooth directly, like before
  HostLink& h=HostLink::instance(); BluetoothSerial bt; bt.client=true; h.set_bluetooth_instance(&bt);
  h.Info("a"); h.Info("b"); assert(bt.out.find("] a\n")!=std::string::npos && bt.out.find("] b\n")!=std::string::npos);
  assert(h.bt_pending_logs()==0); h.service(); puts("noring ok"); }

# CNC-Router-Handwheel
This repo contains the firmware for an ESP32 based CNC router handwheel to be used with Candle2

# Important Note
Candle2 and the bridge communicate with the pendant at 230400 baud. On the original ESP32 the Arduino core runs the UART from the 1 MHz ```REF_TICK``` clock for baud rates up to 250000 (```REF_TICK_BAUDRATE_LIMIT```, in ```esp32-hal-uart.c```), and at 230400 baud I saw corrupted and garbled characters with that clock. They go away on the 80 MHz APB clock.

Since ESP32 Arduino core 3.3.0 the clock can be chosen with ```HardwareSerial::setClockSource()```, so no change to the core is needed any more. The firmware calls

```
Serial.setClockSource(UART_CLK_SRC_APB);
Serial.begin(speed);
```

in ```HostLink``` (before the first ```begin()``` and again whenever the speed is changed). ```setClockSource()``` has to be called before ```begin()``` to take effect. **The firmware requires core 3.3.0 or newer.**

The APB clock runs at 80 MHz as long as the CPU runs at 80 MHz or faster. If you lower the CPU frequency below that, the baud rate follows it, which is why the core defaults to ```REF_TICK``` for lower rates.


## Older cores (before 3.3.0)
There is no ```setClockSource()```. Edit ```esp32-hal-uart.c``` (```packages\esp32\hardware\esp32\<version>\cores\esp32```) and change the define to a limit below 230400, for example


```
#define REF_TICK_BAUDRATE_LIMIT 200000  // this is maximum UART badrate using REF_TICK as clock
```

+and repeat that after every core upgrade.

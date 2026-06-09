@echo off
"C:\Users\dev\AppData\Local\Microsoft\WinGet\Packages\xpack-dev-tools.openocd-xpack_Microsoft.Winget.Source_8wekyb3d8bbwe\xpack-openocd-0.12.0-7\bin\openocd.exe" ^
  -s "C:\Users\dev\AppData\Local\Microsoft\WinGet\Packages\xpack-dev-tools.openocd-xpack_Microsoft.Winget.Source_8wekyb3d8bbwe\xpack-openocd-0.12.0-7\openocd\scripts" ^
  -f interface/cmsis-dap.cfg ^
  -c "cmsis-dap backend usb_bulk; transport select swd; adapter speed 1000" ^
  -f target/stm32h7x.cfg ^
  -c "init; reset run; sleep 500; mww 0x5C003FB0 0xC5ACCE55; mww 0x5C003010 0xEF; mww 0x5C0030F0 0x2; sleep 5000; shutdown"

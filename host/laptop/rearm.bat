@echo off
rem rearm.bat: give slot B of the Pixel 3a XL its 3 starts again, and start it (Windows).    rearm.bat off: back to slot A
rem Needs Google's platform-tools (fastboot.exe), next to this file or on the PATH, and the phone's USB driver. Writes nothing itself:
rem it asks the phone's bootloader. Put the phone in fastboot first: off or restarting, hold Volume Down + Power.
setlocal
cd /d "%~dp0"
set F=fastboot
if exist fastboot.exe set F=.\fastboot.exe
%F% --version >nul 2>&1 || (echo fastboot not found: put Google's platform-tools next to this file or on the PATH & goto end)
echo waiting for the phone in fastboot (Ctrl+C to stop)...
%F% getvar product 2>&1 | findstr /c:"product: bonito" >nul || (echo this is not a Pixel 3a XL, nothing done & goto end)
if /i "%1"=="off" (
	%F% set_active a && echo slot A is active again
	goto end
)
%F% set_active b || goto end
%F% reboot && echo done: slot B starts now, 3 starts in all (this is the first)
:end
pause

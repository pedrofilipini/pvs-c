@echo off
rem Windows version: build libpvs, pvs-cli, test_unit and pvsapp with MinGW-w64 gcc
rem (no other dependencies). Output goes to windows\build.
rem Usage: build.bat            (from any folder)
setlocal
cd /d "%~dp0"
if not exist build mkdir build
rem -Wno-format-truncation: snprintf cutting off a too-long value is intended (newer gcc
rem warns about every bounded copy)
set CFLAGS=-D__USE_MINGW_ANSI_STDIO=1 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -std=gnu11 -I..\include -I..\src
rem the shared library (..\src) plus the Windows network transport (WinHTTP)
set LIBSRC=..\src\compat.c ..\src\util.c ..\src\json.c ..\src\fcgi.c ..\src\models.c ..\src\updaters.c ..\src\pvs.c ..\src\websocket.c ..\src\devices.c ..\src\pvs_find.c http_win.c
for %%f in (%LIBSRC%) do (
  gcc %CFLAGS% -c %%f -o build\%%~nf.o || exit /b 1
)
ar rcs build\libpvs.a build\compat.o build\util.o build\json.o build\fcgi.o build\models.o build\updaters.o build\pvs.o build\websocket.o build\devices.o build\pvs_find.o build\http_win.o || exit /b 1

gcc %CFLAGS% ..\examples\pvs_cli.c build\libpvs.a -lwinhttp -static -o build\pvs-cli.exe || exit /b 1
gcc %CFLAGS% ..\tests\test_unit.c build\libpvs.a -lwinhttp -static -o build\test_unit.exe || exit /b 1
rem connection test for troubleshooting other people's systems (diag\pvs_diag.c)
gcc %CFLAGS% diag\pvs_diag.c app\firewall.c build\libpvs.a -lwinhttp -lws2_32 -liphlpapi -lole32 -loleaut32 -luuid -lshell32 -lversion -ladvapi32 -static -o build\pvs-diag.exe || exit /b 1
windres -I app app\pvsapp.rc -O coff -o build\pvsapp_res.o || exit /b 1
rem remote access for the phone app (WireGuard, ..\remote) is written in Go: with Go installed
rem it is built in, without Go pvsapp is built without it
set REMOTE=
where go >nul 2>nul || goto noremote
pushd ..\remote
set CGO_ENABLED=1
go build -buildmode=c-archive -trimpath -ldflags="-s -w" -o ..\windows\build\libpvsremote.a ./capi
if errorlevel 1 (popd & exit /b 1)
popd
set REMOTE=-DPVS_REMOTE -Ibuild build\libpvsremote.a -lbcrypt -lntdll -lwinmm -luserenv
goto pvsapp
:noremote
echo Go not found: building pvsapp without remote access
:pvsapp
gcc %CFLAGS% app\pvsapp.c ..\src\pvsapp_mdns.c app\sqlite_dyn.c app\httpd.c app\tray.c app\settings.c app\firewall.c build\pvsapp_res.o build\libpvs.a %REMOTE% -lwinhttp -lws2_32 -lshell32 -luser32 -lgdi32 -lcomctl32 -liphlpapi -lmsimg32 -lole32 -loleaut32 -luuid -ladvapi32 -lcomdlg32 -static -o build\pvsapp.exe || exit /b 1
if not exist build\web mkdir build\web
rem the dashboard is shared with the Linux version (..\web)
copy /y ..\web\* build\web\ >nul
copy /y app\pvsapp.ini.example build\ >nul
copy /y app\icon\pvsapp.ico build\ >nul
if not exist build\pvsapp.ini (
  copy app\pvsapp.ini.example build\pvsapp.ini >nul
  echo Created build\pvsapp.ini: run build\pvsapp.exe and use Settings to connect to your PVS
)
echo Build OK: windows\build\libpvs.a pvs-cli.exe test_unit.exe pvsapp.exe

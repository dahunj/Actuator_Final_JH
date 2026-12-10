@echo off
rem ============================================================================
rem  MesAgent - Windows Error Reporting(WER) LocalDumps registration
rem
rem  MesAgent writes its own crash dumps to Dump\ (CrashHandler).
rem  Some crashes bypass the program's handler (heap corruption, stack buffer
rem  overrun / fail-fast). This registers Windows to write a dump for those
rem  cases to Dump\WER\ as well.
rem
rem  * Run as Administrator (right click - Run as administrator).
rem  * Run once per PC. Run again if the program folder moves.
rem  * To remove:
rem      reg delete "HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\MesAgent.exe" /f /reg:64
rem ============================================================================

set "DUMPDIR=%~dp0Dump\WER"
if not exist "%DUMPDIR%" mkdir "%DUMPDIR%"

for %%E in (MesAgent.exe MesAgent_D.exe) do (
  reg add "HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\%%E" /v DumpFolder /t REG_EXPAND_SZ /d "%DUMPDIR%" /f /reg:64
  reg add "HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\%%E" /v DumpType /t REG_DWORD /d 2 /f /reg:64
  reg add "HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\%%E" /v DumpCount /t REG_DWORD /d 5 /f /reg:64
)

echo.
echo Done. WER dumps will be written to "%DUMPDIR%"
pause

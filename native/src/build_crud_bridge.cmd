@echo off
where cl.exe >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
cl /nologo /LD /MT /EHsc /W4 /utf-8 /std:c++17 crud_bridge.cpp user32.lib /link /OUT:CodexCrudBridge.dll

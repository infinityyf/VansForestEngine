@echo off
setlocal
if "%~1"=="" exit /b 2
call "%ProgramFiles%\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64
if errorlevel 1 exit /b 3
cl /nologo /std:c++17 /O2 /EHsc /W4 /TP /Fe:"%~1\PairSelectionCpuBenchmark.exe" /Fo:"%~1\PairSelectionCpuBenchmark.obj" "%~dp0Benchmark-RvtPairSelection.cpp.in"
exit /b %errorlevel%

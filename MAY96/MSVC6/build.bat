@echo off
rem Build MAY96 JAM/UNJAM with Microsoft Visual C++ 6.0.
rem Set VSDIR to your Visual Studio 6.0 installation if it is not in the default location.
if "%VSDIR%"=="" set VSDIR=C:\Program Files (x86)\Microsoft Visual Studio\VC98
if not exist "%VSDIR%\Bin\VCVARS32.BAT" (
  echo Cannot find "%VSDIR%\Bin\VCVARS32.BAT"; set VSDIR and retry.
  exit /b 1
)
call "%VSDIR%\Bin\VCVARS32.BAT" >nul
nmake /nologo /f Makefile %*

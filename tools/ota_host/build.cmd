@echo off
chcp 65001 >nul
setlocal
rem 编译 OtaHost.cs -> OtaHost.exe（使用 Windows 自带的 .NET Framework C# 编译器）
set "CSC=%SystemRoot%\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
if not exist "%CSC%" set "CSC=%SystemRoot%\Microsoft.NET\Framework\v4.0.30319\csc.exe"
if not exist "%CSC%" (
    echo [错误] 找不到 csc.exe
    exit /b 1
)
"%CSC%" -nologo -target:winexe -out:"%~dp0OtaHost.exe" -codepage:65001 ^
    -r:System.Windows.Forms.dll -r:System.Drawing.dll -r:System.Management.dll ^
    "%~dp0OtaHost.cs"
if errorlevel 1 (
    echo 编译失败
    exit /b 1
)
echo 编译成功: %~dp0OtaHost.exe
exit /b 0

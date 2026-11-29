@echo off
chcp 65001 >nul
rem ===========================================================================
rem  clangd-setup.cmd  ——  Keil MDK 工程一键生成 VS Code + clangd 配置
rem
rem  用法（在工程根目录打开 cmd，或直接双击本文件）：
rem      tools\clangd-setup.cmd
rem      tools\clangd-setup.cmd -Project D:\work\demo\project\demo.uvprojx
rem      tools\clangd-setup.cmd -Verify
rem
rem  也可以把 .uvprojx 文件直接拖到本文件上。
rem
rem  本文件只是用临时的 Bypass 执行策略调用同目录的 clangd-setup.ps1，
rem  不会修改系统的执行策略设置。
rem
rem  注意：本文件必须保持 UTF-8 + CRLF 行尾，而且 chcp 65001 必须放在中文之
rem  前，否则 cmd.exe 会按系统代码页（GBK）解码，把批处理语法撑坏。
rem ===========================================================================
setlocal

set "PS1=%~dp0clangd-setup.ps1"
if not exist "%PS1%" (
    echo [错误] 找不到：%PS1%
    exit /b 1
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%PS1%" %*
set "RC=%ERRORLEVEL%"

if not "%RC%"=="0" echo.& echo [退出码 %RC%]

rem 只有从资源管理器双击运行时才暂停，命令行里调用不打扰
echo %cmdcmdline% | find /i "%~nx0" >nul && pause
exit /b %RC%

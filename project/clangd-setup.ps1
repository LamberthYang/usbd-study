#Requires -Version 5.1
<#
.SYNOPSIS
    为 Keil MDK（uVision .uvprojx）工程一键生成 VS Code + clangd 的配置。

.DESCRIPTION
    从 uVision 工程文件里读出：芯片型号、CPU 内核/FPU、宏定义、头文件路径、
    C 语言标准、（若装了 AC6）armclang 的 C 库头文件目录，然后生成：

        <根目录>\.clangd                   clangd 的编译参数（绝对路径）
        <根目录>\.vscode\settings.json     指向 clangd、关闭 cpptools 的 IntelliSense

    以后新建工程，在工程根目录跑一次 clangd-setup.cmd 就行；
    工程里加了源文件目录或宏定义后，重跑一次即可刷新。

.PARAMETER Project
    .uvprojx 文件路径，或它所在的目录。省略时自动在当前目录（含 2 层子目录）里找。

.PARAMETER Target
    多 Target 工程里指定用哪个 Target（默认第一个）。

.PARAMETER Root
    .clangd 和 .vscode 放哪个目录。默认自动推断为“VS Code 打开的那个工程根目录”。

.PARAMETER ArmclangRoot
    Keil 安装目录或 ARMCLANG 目录。自动探测失败时用它手动指定，
    例如 -ArmclangRoot 'D:\Keil\keil5'。

.PARAMETER ClangdPath
    clangd.exe 路径。自动探测失败时手动指定，会写进 .vscode/settings.json。

.PARAMETER ExtraArg
    额外追加的编译参数，可重复，例如 -ExtraArg '-DUSE_FULL_ASSERT'。

.PARAMETER NoSystemHeaders
    不把 armclang 的 C 库头文件目录（stdio.h / string.h 等）加进 -isystem。

.PARAMETER NoVscode
    只生成 .clangd，不动 .vscode/settings.json。

.PARAMETER DryRun
    只打印将要生成的内容，不写任何文件。

.PARAMETER Verify
    生成后用 clangd --check 逐个检查工程里的 .c 文件，报告真实诊断。

.EXAMPLE
    tools\clangd-setup.cmd

.EXAMPLE
    tools\clangd-setup.cmd -Project D:\work\demo\project\demo.uvprojx -Verify

.EXAMPLE
    tools\clangd-setup.cmd -ArmclangRoot 'C:\Keil_v5' -DryRun
#>
[CmdletBinding()]
param(
    [Parameter(Position = 0)]
    [string]$Project,

    [string]$Target,
    [string]$Root,
    [string]$ArmclangRoot,
    [string]$ClangdPath,
    [string[]]$ExtraArg = @(),

    [switch]$NoSystemHeaders,
    [switch]$NoVscode,
    [switch]$DryRun,
    [switch]$Verify
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

# 出错时只打一行人话，不要甩一堆 PowerShell 堆栈给用户
trap {
    Write-Host ''
    Write-Host "    [FAIL] $($_.Exception.Message)" -ForegroundColor Red
    Write-Host ''
    Write-Host '  用法示例：'
    Write-Host '    tools\clangd-setup.cmd'
    Write-Host '    tools\clangd-setup.cmd -Project D:\work\demo\project\demo.uvprojx'
    Write-Host '    tools\clangd-setup.cmd -Verify'
    Write-Host ''
    exit 1
}

# ---------------------------------------------------------------- 输出小工具
function Show-Step { param([string]$Text) Write-Host ''; Write-Host "==> $Text" -ForegroundColor Cyan }
function Show-Ok { param([string]$Text) Write-Host "    [OK]   $Text" -ForegroundColor Green }
function Show-Info { param([string]$Text) Write-Host "    $Text" -ForegroundColor Gray }
function Show-Warn { param([string]$Text) Write-Host "    [WARN] $Text" -ForegroundColor Yellow }
function Show-Fail { param([string]$Text) Write-Host "    [FAIL] $Text" -ForegroundColor Red }

function Write-Utf8NoBom {
    param([string]$Path, [string]$Text)
    $enc = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($Path, $Text, $enc)
}

# ------------------------------------------------------------ 找 .uvprojx
function Resolve-ProjectFile {
    param([string]$Path)

    if ([string]::IsNullOrWhiteSpace($Path)) {
        $cwd = (Get-Location).Path
        $found = @()
        $found += @(Get-ChildItem -LiteralPath $cwd -Filter '*.uvprojx' -File -ErrorAction SilentlyContinue)
        $found += @(Get-ChildItem -LiteralPath $cwd -Filter '*.uvprojx' -File -Recurse -Depth 2 -ErrorAction SilentlyContinue)
        $found = @($found | Sort-Object -Property FullName -Unique)

        if ($found.Count -eq 0) {
            throw "当前目录（含 2 层子目录）里没找到 .uvprojx。请用 -Project 指定，例如：`r`n    clangd-setup.cmd -Project D:\work\demo\project\demo.uvprojx"
        }
        if ($found.Count -gt 1) {
            $list = ($found | ForEach-Object { '        ' + $_.FullName }) -join "`r`n"
            throw "找到多个 .uvprojx，请用 -Project 指定其中一个：`r`n$list"
        }
        return $found[0].FullName
    }

    if (-not (Test-Path -LiteralPath $Path)) { throw "路径不存在：$Path" }
    $full = (Resolve-Path -LiteralPath $Path).Path

    if (Test-Path -LiteralPath $full -PathType Container) {
        $inner = @(Get-ChildItem -LiteralPath $full -Filter '*.uvprojx' -File -ErrorAction SilentlyContinue)
        if ($inner.Count -eq 0) {
            $inner = @(Get-ChildItem -LiteralPath $full -Filter '*.uvprojx' -File -Recurse -Depth 3 -ErrorAction SilentlyContinue)
        }
        if ($inner.Count -eq 0) { throw "这个目录里没有 .uvprojx：$full" }
        if ($inner.Count -gt 1) {
            $list = ($inner | ForEach-Object { '        ' + $_.FullName }) -join "`r`n"
            throw "目录里有多个 .uvprojx，请直接指定文件：`r`n$list"
        }
        return $inner[0].FullName
    }

    if ([System.IO.Path]::GetExtension($full) -ine '.uvprojx') {
        throw "这不是 .uvprojx 工程文件：$full"
    }
    return $full
}

# ------------------------------------------------- CPU / FPU -> clang 参数
function Get-TargetFlags {
    param([string]$CpuSpec)

    $core = $null
    if ($CpuSpec -match 'CPUTYPE\("([^"]+)"\)') { $core = $Matches[1] }

    $fpuNum = 0
    if ($CpuSpec -match 'FPU(\d)') { $fpuNum = [int]$Matches[1] }

    $coreMap = @{
        'Cortex-M0'   = 'cortex-m0'
        'Cortex-M0+'  = 'cortex-m0plus'
        'Cortex-M1'   = 'cortex-m1'
        'Cortex-M3'   = 'cortex-m3'
        'Cortex-M4'   = 'cortex-m4'
        'Cortex-M7'   = 'cortex-m7'
        'Cortex-M23'  = 'cortex-m23'
        'Cortex-M33'  = 'cortex-m33'
        'Cortex-M35P' = 'cortex-m35p'
        'Cortex-M55'  = 'cortex-m55'
        'Cortex-M85'  = 'cortex-m85'
    }

    $flags = New-Object System.Collections.Generic.List[string]
    $flags.Add('--target=arm-none-eabi')
    $flags.Add('-mthumb')

    $known = $false
    if ($core -and $coreMap.ContainsKey($core)) {
        $flags.Add("-mcpu=$($coreMap[$core])")
        $known = $true
    }

    if ($known) {
        if ($fpuNum -le 0) {
            $flags.Add('-mfloat-abi=soft')
        }
        else {
            switch ($core) {
                'Cortex-M7' {
                    if ($fpuNum -ge 3) { $flags.Add('-mfpu=fpv5-d16') }
                    else { $flags.Add('-mfpu=fpv5-sp-d16') }
                }
                'Cortex-M33' { $flags.Add('-mfpu=fpv5-sp-d16') }
                'Cortex-M35P' { $flags.Add('-mfpu=fpv5-sp-d16') }
                'Cortex-M55' { $flags.Add('-mfpu=fpv5-sp-d16') }
                'Cortex-M85' { $flags.Add('-mfpu=fpv5-sp-d16') }
                default { $flags.Add('-mfpu=fpv4-sp-d16') }
            }
            $flags.Add('-mfloat-abi=hard')
        }
    }

    return [pscustomobject]@{
        Flags    = $flags
        Core     = $core
        Fpu      = $fpuNum
        CoreKnown = $known
    }
}

# ---------------------------------------------------- C 语言标准 -> -std=
function Get-StdFlag {
    param($Cads)

    $v6Map = @{
        '1' = 'c90'; '2' = 'gnu90'; '3' = 'c99'; '4' = 'gnu99'
        '5' = 'c11'; '6' = 'gnu11'
    }

    $gnu = ($Cads.uGnu -eq '1')
    $std = ''

    $v6 = [string]$Cads.v6Lang
    if ($v6 -and $v6Map.ContainsKey($v6)) { $std = $v6Map[$v6] }

    if (-not $std) {
        if ($Cads.uC99 -eq '1') { $std = 'c99' } else { $std = 'c90' }
        if ($gnu) { $std = 'gnu' + $std.Substring(1) }
        return $std
    }

    # v6Lang 说的是 c99，但 Keil 里勾了 "GNU extensions" 时，实际编的是 gnu99
    if ($gnu -and $std -notlike 'gnu*') {
        if ($std -in @('c90', 'c99', 'c11')) { $std = 'gnu' + $std.Substring(1) }
    }
    return $std
}

# --------------------------------------------------------- 找 armclang
function Find-Armclang {
    param([string]$Explicit)

    $tried = New-Object System.Collections.Generic.List[string]
    $roots = New-Object System.Collections.Generic.List[string]

    if ($Explicit) {
        $e = $Explicit.TrimEnd('\')
        $tried.Add($e)
        $roots.Add($e)
        # 允许直接给 ...\ARM\ARMCLANG 或 ...\ARM\ARMCLANG\bin
        if ($e -match '\\ARMCLANG(\\bin)?$') {
            $roots.Add(($e -replace '\\ARMCLANG(\\bin)?$', ''))
        }
    }

    if ($env:ARMCLANG_ROOT) { $roots.Add($env:ARMCLANG_ROOT) }

    # 注册表里 uVision 的安装路径是最可靠的线索
    $regKeys = @(
        'HKLM:\SOFTWARE\WOW6432Node\Keil\Products\MDK',
        'HKLM:\SOFTWARE\Keil\Products\MDK',
        'HKLM:\SOFTWARE\WOW6432Node\Keil\Products\ARM',
        'HKLM:\SOFTWARE\Keil\Products\ARM'
    )
    foreach ($k in $regKeys) {
        try {
            $v = Get-ItemProperty -Path $k -Name 'Path' -ErrorAction Stop
            if ($v.Path) { $roots.Add($v.Path.TrimEnd('\')) }
        }
        catch { }
    }

    # 常见安装位置
    foreach ($p in @(
            'C:\Keil_v5', 'C:\Keil', 'C:\Keil5', 'D:\Keil_v5', 'D:\Keil', 'D:\Keil5',
            (Join-Path $env:ProgramFiles 'Keil_v5'),
            (Join-Path ${env:ProgramFiles(x86)} 'Keil_v5')
        )) {
        if ($p -and (Test-Path -LiteralPath $p)) { $roots.Add($p.TrimEnd('\')) }
    }

    # 各盘符下一层里带 Keil 的目录（能覆盖 D:\Keil\keil5 这种多层写法）
    try {
        foreach ($d in (Get-PSDrive -PSProvider FileSystem -ErrorAction SilentlyContinue)) {
            if (-not $d.Root) { continue }
            $one = @(Get-ChildItem -LiteralPath $d.Root -Directory -ErrorAction SilentlyContinue |
                    Where-Object { $_.Name -match 'Keil' })
            foreach ($o in $one) { $roots.Add($o.FullName) }
        }
    }
    catch { }

    $candidates = New-Object System.Collections.Generic.List[string]
    foreach ($r in ($roots | Where-Object { $_ } | Sort-Object -Unique)) {
        $candidates.Add((Join-Path $r 'ARM\ARMCLANG\bin\armclang.exe'))
        $candidates.Add((Join-Path $r 'bin\armclang.exe'))
        try {
            foreach ($sub in (Get-ChildItem -LiteralPath $r -Directory -ErrorAction SilentlyContinue)) {
                $candidates.Add((Join-Path $sub.FullName 'ARM\ARMCLANG\bin\armclang.exe'))
            }
        }
        catch { }
    }

    foreach ($c in ($candidates | Sort-Object -Unique)) {
        if ($c -and (Test-Path -LiteralPath $c -PathType Leaf)) {
            $bin = Split-Path -Parent $c
            $armclangDir = Split-Path -Parent $bin            # ...\ARMCLANG
            $include = Join-Path $armclangDir 'include'
            return [pscustomobject]@{
                Exe     = $c
                Include = $(if (Test-Path -LiteralPath $include) { $include } else { $null })
            }
        }
    }
    return $null
}

# ----------------------------------------------------------- 找 clangd
function Find-Clangd {
    param([string]$Explicit)

    if ($Explicit) {
        if (-not (Test-Path -LiteralPath $Explicit -PathType Leaf)) { throw "clangd.exe 不存在：$Explicit" }
        return (Resolve-Path -LiteralPath $Explicit).Path
    }

    $cmd = Get-Command 'clangd' -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    foreach ($p in @(
            (Join-Path $env:LOCALAPPDATA 'Programs\clangd\bin\clangd.exe'),
            (Join-Path $env:LOCALAPPDATA 'Programs\LLVM\bin\clangd.exe'),
            (Join-Path $env:ProgramFiles 'LLVM\bin\clangd.exe'),
            (Join-Path ${env:ProgramFiles(x86)} 'LLVM\bin\clangd.exe')
        )) {
        if ($p -and (Test-Path -LiteralPath $p -PathType Leaf)) { return $p }
    }

    # 解压版 clangd 常见：...\clangd\clangd_<ver>\bin\clangd.exe
    $base = Join-Path $env:LOCALAPPDATA 'Programs\clangd'
    if (Test-Path -LiteralPath $base) {
        $hit = Get-ChildItem -LiteralPath $base -Filter 'clangd.exe' -File -Recurse -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if ($hit) { return $hit.FullName }
    }
    return $null
}

# ------------------------------------------- 把旧 settings.json 读成有序字典
function ConvertTo-OrderedMap {
    param($InputObject)
    $map = [ordered]@{}
    if ($null -eq $InputObject) { return $map }
    foreach ($prop in $InputObject.PSObject.Properties) {
        if ($prop.Value -is [System.Management.Automation.PSCustomObject]) {
            $map[$prop.Name] = ConvertTo-OrderedMap $prop.Value
        }
        else {
            $map[$prop.Name] = $prop.Value
        }
    }
    return $map
}

# ================================================================ 主流程
$projFile = Resolve-ProjectFile -Path $Project
$projDir = Split-Path -Parent $projFile

Show-Step '读取 uVision 工程'
Show-Info "工程文件：$projFile"

try {
    [xml]$xml = Get-Content -LiteralPath $projFile -Raw -Encoding UTF8
}
catch {
    throw "解析 .uvprojx 失败（文件可能损坏）：$($_.Exception.Message)"
}

$allTargets = @($xml.Project.Targets.Target)
if ($allTargets.Count -eq 0) { throw '工程里没有任何 Target。' }

$uv = $null
if ($Target) {
    $uv = $allTargets | Where-Object { $_.TargetName -eq $Target } | Select-Object -First 1
    if (-not $uv) {
        $names = ($allTargets | ForEach-Object { $_.TargetName }) -join ', '
        throw "没有名为 '$Target' 的 Target。可选：$names"
    }
}
else {
    $uv = $allTargets[0]
    if ($allTargets.Count -gt 1) {
        $names = ($allTargets | ForEach-Object { $_.TargetName }) -join ', '
        Show-Warn "工程有 $($allTargets.Count) 个 Target（$names），默认用第一个 '$($uv.TargetName)'。"
        Show-Warn '其它 Target 请加 -Target <名字> 单独生成。'
    }
}

$commonOpt = $uv.TargetOption.TargetCommonOption
$armAds = $uv.TargetOption.TargetArmAds
$cads = $armAds.Cads
$vctrl = $cads.VariousControls

$device = [string]$commonOpt.Device
$cpuSpec = [string]$commonOpt.Cpu

Show-Info "Target：$($uv.TargetName)"
Show-Info "芯片  ：$device"

if ([string]$uv.uAC6 -ne '1') {
    Show-Warn '这个工程用的是 ARM Compiler 5（armcc），不是 AC6。clangd 无法完整模拟 armcc，'
    Show-Warn '生成的配置仍可用，但可能出现较多误报。建议在 Keil 里切到 AC6：'
    Show-Warn '  Options for Target → Target → ARM Compiler 选 V6.x'
}

# ---- 根目录
if (-not $Root) {
    $cwd = (Get-Location).Path.TrimEnd('\')
    if ($projDir -ieq $cwd -or $projDir.StartsWith($cwd + '\', [StringComparison]::OrdinalIgnoreCase)) {
        $Root = $cwd
    }
    elseif ((Split-Path -Leaf $projDir) -ieq 'project') {
        $Root = Split-Path -Parent $projDir
    }
    else {
        $Root = $projDir
    }
}
if (-not (Test-Path -LiteralPath $Root)) { throw "根目录不存在：$Root" }
$Root = (Resolve-Path -LiteralPath $Root).Path

# ---- 编译参数
$tf = Get-TargetFlags -CpuSpec $cpuSpec

$flags = New-Object System.Collections.Generic.List[string]
foreach ($f in $tf.Flags) { $flags.Add($f) }

if (-not $tf.CoreKnown) {
    Show-Warn "认不出 CPU 描述里的内核（$cpuSpec）。已省略 -mcpu，clangd 可能会用错架构宏。"
    Show-Warn '可以后续手工在 .clangd 里补 -mcpu=cortex-m4 之类。'
}
else {
    $fpuText = if ($tf.Fpu -gt 0) { "FPU$($tf.Fpu)（硬浮点）" } else { '无 FPU（软浮点）' }
    Show-Info "内核  ：$($tf.Core)  $fpuText"
}

$std = Get-StdFlag -Cads $cads
$flags.Add("-std=$std")
Show-Info "C 标准：$std"

# 宏定义
$defineText = [string]$vctrl.Define
$defines = @()
if ($defineText) {
    $defines = @($defineText -split '[,\s]+' | Where-Object { $_ })
}
foreach ($d in $defines) { $flags.Add("-D$d") }
Show-Info "宏定义：$(if ($defines.Count) { $defines -join ', ' } else { '（无）' })"

# 头文件路径（Keil 里是相对 .uvprojx 所在目录的）
$incText = [string]$vctrl.IncludePath
$rawIncludes = @()
if ($incText) {
    $rawIncludes = @($incText -split ';' | ForEach-Object { $_.Trim().TrimEnd('\') } | Where-Object { $_ })
}

$includes = New-Object System.Collections.Generic.List[string]
$missing = New-Object System.Collections.Generic.List[string]
foreach ($inc in $rawIncludes) {
    if ($inc -match '^[A-Za-z]:') { $abs = $inc } else { $abs = Join-Path $projDir $inc }
    try {
        $abs = [System.IO.Path]::GetFullPath($abs)
    }
    catch {
        Show-Warn "头文件路径写法不认识，已跳过：$inc"
        continue
    }
    $abs = $abs -replace '\\', '/'
    if (-not (Test-Path -LiteralPath $abs)) {
        $missing.Add($abs)
        continue
    }
    if (-not $includes.Contains($abs)) { $includes.Add($abs) }
}
foreach ($i in $includes) { $flags.Add("-I$i") }
Show-Info "头文件路径：$($includes.Count) 条"
if ($missing.Count -gt 0) {
    foreach ($m in $missing) { Show-Warn "路径不存在，已跳过：$m" }
}

# armclang 的 C 库头文件
$armclang = Find-Armclang -Explicit $ArmclangRoot
$useSystemHeaders = $false
if ($armclang -and $armclang.Include -and -not $NoSystemHeaders) {
    $sysInc = ($armclang.Include -replace '\\', '/')
    $flags.Add('-isystem')
    $flags.Add($sysInc)
    $useSystemHeaders = $true
}

# Keil 里手工填的 MiscControls
$miscText = [string]$vctrl.MiscControls
if ($miscText) {
    $misc = @([regex]::Matches($miscText, '"(?:[^"]*)"|\S+') | ForEach-Object { $_.Value.Trim('"') } | Where-Object { $_ })
    foreach ($m in $misc) { $flags.Add($m) }
    Show-Info "MiscControls：$($misc -join ' ')"
}

foreach ($e in $ExtraArg) { if ($e) { $flags.Add($e) } }

# ---- 报告环境
Show-Step '检查工具链'
if ($armclang) {
    Show-Ok "armclang：$($armclang.Exe)"
    if ($useSystemHeaders) { Show-Ok "C 库头文件：$($armclang.Include)" }
    elseif ($NoSystemHeaders) { Show-Info '已按 -NoSystemHeaders 跳过 C 库头文件' }
    else { Show-Warn '没找到 armclang 的 include 目录，stdio.h / string.h 可能被报找不到' }
}
else {
    Show-Warn '没找到 armclang（AC6）。stdio.h / string.h 这类 C 库头文件会报找不到。'
    Show-Warn "如果是自己装的 Keil，加参数指定一次即可：-ArmclangRoot 'D:\Keil\keil5'"
}

$clangdExe = Find-Clangd -Explicit $ClangdPath
if ($clangdExe) {
    $ver = (& $clangdExe --version 2>&1 | Select-Object -First 1)
    Show-Ok "clangd：$clangdExe"
    Show-Info "版本  ：$ver"
}
else {
    Show-Warn '没找到 clangd.exe。VS Code 的 clangd 扩展首次启动时会提示下载，按提示装即可。'
    Show-Warn '装好后再跑一次本脚本（或加 -ClangdPath 指定），才能把路径写进 settings.json。'
}

# ---- 生成 .clangd
$yaml = New-Object System.Collections.Generic.List[string]
$yaml.Add('# ---------------------------------------------------------------------------')
$yaml.Add('# .clangd —— 由 tools/clangd-setup.ps1 自动生成，请勿手工修改')
$yaml.Add("# 工程  : $(Split-Path -Leaf $projFile)   target: $($uv.TargetName)")
$yaml.Add("# 芯片  : $device   $($tf.Core)   $std")
$yaml.Add('#')
$yaml.Add('# 改完 Keil 工程（加头文件目录 / 宏定义 / 换芯片）后，重跑一次：')
$yaml.Add('#     tools\clangd-setup.cmd')
$yaml.Add('#')
$yaml.Add('# 为什么是绝对路径：没有 compile_commands.json 时，clangd 把编译命令的')
$yaml.Add('# 工作目录当成“源文件所在目录”，相对路径的 -I 会全部失效。')
$yaml.Add('# 换电脑或挪动目录后，重跑脚本刷新即可。')
$yaml.Add('# ---------------------------------------------------------------------------')
$yaml.Add('CompileFlags:')
$yaml.Add('  Add:')
foreach ($f in $flags) { $yaml.Add("    - '$f'") }
$yaml.Add('---')
$yaml.Add('If:')
$yaml.Add('  PathMatch: .*\.h$')
$yaml.Add('CompileFlags:')
$yaml.Add('  Add:')
$yaml.Add("    - '-x'")
$yaml.Add("    - 'c-header'")

$clangdFile = Join-Path $Root '.clangd'
$clangdText = ($yaml -join "`r`n") + "`r`n"

Show-Step '生成 .clangd'
if ($DryRun) {
    Show-Info "（DryRun，不写文件）目标：$clangdFile"
    Write-Host ''
    Write-Host $clangdText
}
else {
    $unchanged = $false
    if (Test-Path -LiteralPath $clangdFile) {
        $old = [System.IO.File]::ReadAllText($clangdFile)
        if ($old -eq $clangdText) {
            $unchanged = $true
        }
        elseif ($old -notmatch 'clangd-setup\.ps1') {
            $bak = "$clangdFile.bak-" + (Get-Date -Format 'yyyyMMdd-HHmmss')
            Copy-Item -LiteralPath $clangdFile -Destination $bak -Force
            Show-Warn "原有的 .clangd 不是本脚本生成的，已备份到：$bak"
        }
    }

    if ($unchanged) {
        Show-Ok "$clangdFile  （内容没变，未改动）"
    }
    else {
        Write-Utf8NoBom -Path $clangdFile -Text $clangdText
        Show-Ok $clangdFile
    }
    Show-Info "共 $($flags.Count) 条编译参数（$($includes.Count) 条 -I）"
}

# ---- 生成 .vscode/settings.json
if (-not $NoVscode) {
    Show-Step '配置 .vscode/settings.json'

    $clangdArgs = New-Object System.Collections.Generic.List[string]
    $clangdArgs.Add('--background-index')
    $clangdArgs.Add('--clang-tidy=false')
    $clangdArgs.Add('--header-insertion=never')
    $clangdArgs.Add('--completion-style=detailed')
    $clangdArgs.Add('--all-scopes-completion')
    $clangdArgs.Add('--pch-storage=memory')
    if ($armclang) { $clangdArgs.Add("--query-driver=$($armclang.Exe)") }

    $vcDir = Join-Path $Root '.vscode'
    $vcFile = Join-Path $vcDir 'settings.json'

    if ($DryRun) {
        Show-Info "（DryRun，不写文件）目标：$vcFile"
        $preview = [ordered]@{}
        if ($clangdExe) { $preview['clangd.path'] = $clangdExe }
        $preview['clangd.arguments'] = @($clangdArgs)
        $preview['C_Cpp.intelliSenseEngine'] = 'disabled'
        Write-Host ''
        Write-Host ($preview | ConvertTo-Json -Depth 5)
    }
    else {
        $settings = [ordered]@{}
        $canWrite = $true

        if (Test-Path -LiteralPath $vcFile) {
            $raw = [System.IO.File]::ReadAllText($vcFile)
            if ($raw.Trim()) {
                try {
                    $parsed = $raw | ConvertFrom-Json
                    $settings = ConvertTo-OrderedMap $parsed
                }
                catch {
                    $canWrite = $false
                    Show-Warn '现有 settings.json 里有注释或格式不合法，无法自动合并（怕把你的设置写坏）。'
                    Show-Warn "已把需要的配置写到：$vcFile.clangd-new"
                    Show-Warn '把里面 clangd.* 和 C_Cpp.* 几项手工合并进去即可。'
                    $vcFile = "$vcFile.clangd-new"
                    $settings = [ordered]@{}
                }
            }
        }

        if (-not (Test-Path -LiteralPath $vcDir)) {
            New-Item -ItemType Directory -Path $vcDir -Force | Out-Null
        }

        if ($clangdExe) { $settings['clangd.path'] = $clangdExe }
        $settings['clangd.arguments'] = @($clangdArgs)
        # cpptools 的 IntelliSense 和 clangd 会抢同一个文件，必须关掉一个
        $settings['C_Cpp.intelliSenseEngine'] = 'disabled'

        $jsonText = ($settings | ConvertTo-Json -Depth 8) + "`r`n"

        $stale = $false
        if ((Test-Path -LiteralPath $vcFile) -and -not $vcFile.EndsWith('.clangd-new')) {
            $cur = [System.IO.File]::ReadAllText($vcFile)
            if ($cur -eq $jsonText) { $stale = $true }
        }

        if ($stale) {
            Show-Ok "$vcFile  （内容没变，未改动）"
        }
        else {
            if ($canWrite -and (Test-Path -LiteralPath $vcFile) -and -not $vcFile.EndsWith('.clangd-new')) {
                $bak = Join-Path $vcDir ('settings.json.bak-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
                Copy-Item -LiteralPath $vcFile -Destination $bak -Force
                Show-Info "原文件已备份：$bak"
            }
            Write-Utf8NoBom -Path $vcFile -Text $jsonText
            Show-Ok $vcFile
        }
        Show-Info '已关闭 C/C++ 扩展的 IntelliSense（clangd 和它不能同时用）'
    }
}

# ---- 验证
if ($Verify) {
    Show-Step '用 clangd --check 验证'

    if (-not $clangdExe) { throw '找不到 clangd.exe，无法验证。用 -ClangdPath 指定后重试。' }
    if ($DryRun) { Show-Info '（DryRun 模式，跳过验证）' }
    else {
        $srcFiles = @()
        foreach ($g in @($uv.Groups.Group)) {
            foreach ($f in @($g.Files.File)) {
                $p = [string]$f.FilePath
                if (-not $p) { continue }
                if ($p -notmatch '\.c$') { continue }
                if ($p -match '^[A-Za-z]:') { $abs = $p } else { $abs = Join-Path $projDir $p }
                if (Test-Path -LiteralPath $abs) { $srcFiles += (Resolve-Path -LiteralPath $abs).Path }
            }
        }
        $srcFiles = @($srcFiles | Sort-Object -Unique)

        if ($srcFiles.Count -eq 0) {
            Show-Warn '工程文件列表里没有 .c 文件，跳过验证。'
        }
        else {
            Show-Info "检查 $($srcFiles.Count) 个源文件（每个约 1 秒，请稍等）…"
            $bad = 0
            $totalErr = 0
            foreach ($src in $srcFiles) {
                # clangd 把日志写到 stderr；PS 5.1 在 Stop 模式下会把它当终止性异常
                $oldEap = $ErrorActionPreference
                $ErrorActionPreference = 'Continue'
                $out = & $clangdExe "--check=$src" 2>&1 | Out-String
                $ErrorActionPreference = $oldEap

                $errLines = @([regex]::Matches($out, '(?m)^E\[[\d:.]+\] \[') | ForEach-Object { $_.Value })
                $errCount = $errLines.Count
                $totalErr += $errCount

                $rel = $src.Replace($Root + '\', '')
                if ($errCount -eq 0) {
                    Write-Host ("    [OK]   {0}" -f $rel) -ForegroundColor Green
                }
                else {
                    $bad++
                    Write-Host ("    [FAIL] {0}  ({1} 条诊断)" -f $rel, $errCount) -ForegroundColor Red
                    $detail = @($out -split "`r?`n" | Where-Object { $_ -match '^E\[[\d:.]+\] \[' } | Select-Object -First 3)
                    foreach ($d in $detail) { Write-Host "           $d" -ForegroundColor DarkYellow }
                }
            }

            Write-Host ''
            if ($bad -eq 0) {
                Show-Ok "全部通过：$($srcFiles.Count) 个文件，0 条诊断。"
            }
            else {
                Show-Warn "$bad 个文件有诊断，共 $totalErr 条（见上面逐条输出）。"
                Show-Warn '常见原因：缺某个头文件目录（回 Keil 里补 IncludePath 后重跑）、'
                Show-Warn '或者工程确实用了 AC6 特有的写法。'
            }
        }
    }
}

# ---- 收尾
Show-Step '完成'
Write-Host ''
Write-Host '  接下来：'
Write-Host '    1) 打开 VS Code（已开着就 Ctrl+Shift+P → clangd: Restart language server）'
Write-Host '    2) 打开任意 .c 文件，右下角状态栏出现 clangd 就说明生效了'
Write-Host '    3) 跳转/补全用 F12 / Ctrl+Click / 输入时自动弹出'
Write-Host ''
Write-Host '  排查：'
Write-Host '    - 大面积“file not found” → 回 Keil 补 IncludePath 后重跑本脚本'
Write-Host '    - 想让它变快/变安静 → 改 .vscode/settings.json 里的 clangd.arguments'
Write-Host '    - 重跑本脚本会刷新配置，旧文件自动备份'
Write-Host ''

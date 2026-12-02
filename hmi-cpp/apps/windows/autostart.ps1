# 开机自启动：登录 Windows 以后自动把控制核心（tec_core）和触摸屏界面（tec_hmi）开起来。
# 不直接运行这个文件——双击旁边的 install-autostart.bat（装）/ uninstall-autostart.bat（卸）。
#
# 为什么用「任务计划程序」，不放进「启动」文件夹：tec_core 要管理员权限（改网口地址走 netsh），
# 放在「启动」文件夹里每次开机都弹一次 UAC，现场没人点就起不来。任务计划里勾「最高权限」就不弹。
#
# 为什么不用一行 schtasks 建：schtasks 建出来的任务带两个缺省——「运行超过 3 天就停掉」和
# 「只在接着电源时才启动」，命令行上改不了。控制核心是一直开着的，跑到第三天被系统停掉是不能接受的。
#
# 为什么是「登录时」不是「开机时」：界面要画在登录以后的桌面上，没人登录时没有桌面可画。
# 所以无人值守的机器还要把 Windows 设成自动登录（装完会提醒）。
#
# 这里只管「开机起来」，不管「崩了再拉起来」：核心自己会退（系统设置页的「退出」、通信设置页改完
# 串口的「重启控制核心」——后者是它自己先开一个新的再退）。外面再套一个守着它的，分不清是崩了还是
# 人让它退的，会和这两个键打架。要做得让核心自己说清楚「这次是不是故意退的」，那是程序里的事。
#
# 文件要存成带 BOM 的 UTF-8：Windows 自带的 PowerShell 5.1 读不带 BOM 的脚本按系统代码页读，中文会乱。
param([switch]$Remove)
$ErrorActionPreference = 'Stop'

$dir   = Split-Path -Parent $MyInvocation.MyCommand.Path
$tpath = '\TEC\'
$names = 'tec_core', 'tec_hmi'

function Stop-Here($msg) { Write-Host $msg -ForegroundColor Red; exit 1 }

if ($Remove) {
    foreach ($n in $names) {
        if (Get-ScheduledTask -TaskPath $tpath -TaskName $n -ErrorAction SilentlyContinue) {
            Unregister-ScheduledTask -TaskPath $tpath -TaskName $n -Confirm:$false
            Write-Host "已取消：$n"
        } else {
            Write-Host "本来就没装：$n"
        }
    }
    Write-Host '开机不再自动启动。正在运行的程序没有动。'
    exit 0
}

$core = Join-Path $dir 'tec_core.exe'
$hmi  = Join-Path $dir 'tec_hmi.exe'
if (-not (Test-Path -LiteralPath $core)) { Stop-Here "这个文件夹里没有 tec_core.exe：$dir`n把这几个脚本和 tec_core.exe、tec_hmi.exe 放在同一个文件夹里再双击。" }
if (-not (Test-Path -LiteralPath $hmi))  { Stop-Here "这个文件夹里没有 tec_hmi.exe：$dir" }
if (-not (Test-Path -LiteralPath (Join-Path $dir 'assets'))) { Stop-Here "这个文件夹里没有 assets 文件夹（字体和图片），界面起不来：$dir" }

# 任务挂在「现在坐在这台机器前登录着的那个人」名下。不用「当前进程是谁」：
# 弹 UAC 时要是输的是另一个管理员的账号密码，当前进程就成了那个管理员，任务会挂错人
$user = (Get-CimInstance Win32_ComputerSystem).UserName
if (-not $user) { $user = [Security.Principal.WindowsIdentity]::GetCurrent().Name }

# 数据目录：不问人，自己找（用户 2026-12-02：不知道该填什么，就按现在在用的那个）。
# 程序不带 --data 时把数据放在「启动它的那个文件夹」下面的 data 里，所以「现在在用的」取决于平时怎么开它：
#   双击 tec_core.exe                     → 程序旁边的 data
#   照编译说明先 cd 到 hmi-cpp 再敲命令   → hmi-cpp\data（程序在 hmi-cpp\build\Release 里，往上两层）
# 找的顺序：以前装过自启动就接着用那个（重装不该把数据换地方）→ 上面两处里有 settings.json 的、
# 最近写过东西的那一个 → 都没有（新机器）就用程序旁边的 data。
# 任务里必须写成完整路径：任务计划启动时的「当前文件夹」和平时手敲时不是一回事
function Last-Write($d) {
    (Get-ChildItem -LiteralPath $d -Force | Sort-Object LastWriteTime -Descending | Select-Object -First 1).LastWriteTime
}
$beside = Join-Path $dir 'data'
$data = $null; $why = ''; $others = @()
$old = Get-ScheduledTask -TaskPath $tpath -TaskName 'tec_core' -ErrorAction SilentlyContinue
if ($old -and $old.Actions[0].Arguments -match '--data\s+"([^"]+)"') { $data = $Matches[1]; $why = '上次装自启动时用的就是它' }
if (-not $data) {
    $cands = @($beside, (Join-Path $dir '..\..\data')) |
        Where-Object { Test-Path -LiteralPath (Join-Path $_ 'settings.json') } |
        ForEach-Object { (Resolve-Path -LiteralPath $_).Path } | Select-Object -Unique |
        Sort-Object { Last-Write $_ } -Descending
    if ($cands) {
        $cands = @($cands)
        $data = $cands[0]; $why = '里面有这台设备的设置，而且最近用过'
        if ($cands.Count -gt 1) { $others = $cands[1..($cands.Count - 1)] }
    } else {
        $data = $beside; $why = '没找到用过的数据目录，按新机器放在程序旁边'
    }
}
$data = $data.TrimEnd('\')                 # 结尾的反斜杠后面紧跟引号，会把引号吃掉
New-Item -ItemType Directory -Force -Path $data | Out-Null

# 一直开着的程序：不限运行时间、用电池也照样启动、已经开着就不再开第二个
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
            -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew

# 控制核心：最高权限（不弹 UAC）。
# 它是个命令行程序，直接起会在屏幕上留一个黑框。所以让系统自带的 conhost 用「不开窗口」的方式带它起来
# （conhost --headless，Windows 10 1809 以后都有）；核心自己重启时新的那一个接着用这个看不见的控制台。
# 找不到 conhost 的老系统就照原来那样直接起（会有黑框，但能用）
$conhost = Join-Path $env:SystemRoot 'System32\conhost.exe'
if (Test-Path -LiteralPath $conhost) {
    $a = New-ScheduledTaskAction -Execute $conhost -Argument "--headless `"$core`" --data `"$data`"" -WorkingDirectory $dir
} else {
    $a = New-ScheduledTaskAction -Execute $core -Argument "--data `"$data`"" -WorkingDirectory $dir
}
$t = New-ScheduledTaskTrigger -AtLogOn -User $user
$p = New-ScheduledTaskPrincipal -UserId $user -LogonType Interactive -RunLevel Highest
Register-ScheduledTask -TaskPath $tpath -TaskName 'tec_core' -Action $a -Trigger $t -Principal $p -Settings $settings -Force | Out-Null

# 界面：普通权限，晚 10 秒（等核心把端口开好；没等到也不要紧，界面连不上会自己接着连）
$a = New-ScheduledTaskAction -Execute $hmi -Argument '--fullscreen' -WorkingDirectory $dir
$t = New-ScheduledTaskTrigger -AtLogOn -User $user
$t.Delay = 'PT10S'
$p = New-ScheduledTaskPrincipal -UserId $user -LogonType Interactive -RunLevel Limited
Register-ScheduledTask -TaskPath $tpath -TaskName 'tec_hmi' -Action $a -Trigger $t -Principal $p -Settings $settings -Force | Out-Null

Write-Host ''
Write-Host '装好了。' -ForegroundColor Green
Write-Host "  登录的账号：$user"
Write-Host "  程序：      $dir"
Write-Host "  数据目录：  $data （$why）"
foreach ($o in $others) { Write-Host "              另外还有一处也有数据，没有用它：$o" -ForegroundColor Yellow }
Write-Host ''
Write-Host '下次这个账号登录 Windows 时，控制核心和界面会自己起来。'
Write-Host '还要做一件事：让 Windows 开机自动登录，不然停在输密码那一屏，程序不会启动。'
Write-Host '  按 Win+R，输入 netplwiz，去掉「要使用本计算机，用户必须输入用户名和密码」的勾。'
Write-Host '数据目录不对的话：任务计划程序 → 任务计划程序库 → TEC → tec_core → 属性 → 操作，改 --data 后面的路径。'
Write-Host '程序换了文件夹要重装一遍（任务里记的是现在这个位置）。取消自启动：双击 uninstall-autostart.bat。'

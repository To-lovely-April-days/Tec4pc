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
# 界面怎么起（用户 2026-12-03 定的）：把它设成这个账号的「系统外壳」——登录以后 Windows 本来要先起
# 资源管理器（桌面、任务栏都是它画的），改成直接起 tec_hmi。这样登录完第一眼就是界面，不露桌面，
# 也不用等桌面加载完任务计划才轮到它（原来还特意晚 10 秒）。只改这一个账号，别的账号登录还是普通桌面。
# 代价是这个账号没有桌面：所以界面带着 --shell 起，它退出（或者起不来）的时候自己把桌面带起来。
# 想照老办法（留着桌面，界面由任务计划带起来）就加 -Desktop：
#     powershell -ExecutionPolicy Bypass -File autostart.ps1 -Desktop
#
# 这里只管「开机起来」，不管「崩了再拉起来」：核心自己会退（系统设置页的「退出」、通信设置页改完
# 串口的「重启控制核心」——后者是它自己先开一个新的再退）。外面再套一个守着它的，分不清是崩了还是
# 人让它退的，会和这两个键打架。要做得让核心自己说清楚「这次是不是故意退的」，那是程序里的事。
#
# 文件要存成带 BOM 的 UTF-8：Windows 自带的 PowerShell 5.1 读不带 BOM 的脚本按系统代码页读，中文会乱。
param([switch]$Remove, [switch]$Desktop)
$ErrorActionPreference = 'Stop'

$dir   = Split-Path -Parent $MyInvocation.MyCommand.Path
$tpath = '\TEC\'
$names = 'tec_core', 'tec_hmi'
$fwName = 'TEC core'       # 防火墙里放行控制核心的那条规则叫这个名字：装的时候加、卸的时候删，都按它找

function Stop-Here($msg) { Write-Host $msg -ForegroundColor Red; exit 1 }

# 「登录后起哪个程序当外壳」记在那个账号自己的注册表里。脚本是提了权限跑的，「当前用户」不一定是
# 坐在机器前的那个人（见下面 $user 的说明），所以按账号的 SID 去找他那一份，不用 HKCU
function Shell-Key($account) {
    $sid = (New-Object Security.Principal.NTAccount($account)).Translate([Security.Principal.SecurityIdentifier]).Value
    "Registry::HKEY_USERS\$sid\Software\Microsoft\Windows NT\CurrentVersion\Winlogon"
}
# 把外壳还成 Windows 原来的（这一项删掉就是用全机缺省的资源管理器）。只删我们写的，别人设的不碰
function Restore-Shell($account) {
    $k = Shell-Key $account
    $v = (Get-ItemProperty -Path $k -Name Shell -ErrorAction SilentlyContinue).Shell
    if ($v -and $v -match 'tec_hmi') { Remove-ItemProperty -Path $k -Name Shell; return $true }
    return $false
}

if ($Remove) {
    $who = (Get-CimInstance Win32_ComputerSystem).UserName
    if (-not $who) { $who = [Security.Principal.WindowsIdentity]::GetCurrent().Name }
    if (Restore-Shell $who) { Write-Host "已把 $who 的桌面还回来（下次登录是普通的 Windows 桌面）" }
    foreach ($n in $names) {
        if (Get-ScheduledTask -TaskPath $tpath -TaskName $n -ErrorAction SilentlyContinue) {
            Unregister-ScheduledTask -TaskPath $tpath -TaskName $n -Confirm:$false
            Write-Host "已取消：$n"
        } else {
            Write-Host "本来就没装：$n"
        }
    }
    try {
        $r = Get-NetFirewallRule -DisplayName $fwName -ErrorAction SilentlyContinue
        if ($r) { $r | Remove-NetFirewallRule; Write-Host '已删掉防火墙里放行控制核心的那条规则（别的电脑连不进来了）' }
    } catch { Write-Host "防火墙里那条规则没删掉：$($_.Exception.Message)" -ForegroundColor Yellow }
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

if ($Desktop) {
    # 老办法：留着桌面，界面由任务计划带起来。不再晚 10 秒——界面现在自己有启动画面，核心没好就放着动画等
    Restore-Shell $user | Out-Null
    $a = New-ScheduledTaskAction -Execute $hmi -Argument '--fullscreen' -WorkingDirectory $dir
    $t = New-ScheduledTaskTrigger -AtLogOn -User $user
    $p = New-ScheduledTaskPrincipal -UserId $user -LogonType Interactive -RunLevel Limited
    Register-ScheduledTask -TaskPath $tpath -TaskName 'tec_hmi' -Action $a -Trigger $t -Principal $p -Settings $settings -Force | Out-Null
} else {
    # 界面当外壳。以前装过任务计划那一种的，把那个任务去掉，不然登录后会起两个界面
    $k = Shell-Key $user
    if (-not (Test-Path -LiteralPath $k)) { Stop-Here "找不到 $user 的注册表（这个账号要正登录着才能装）。" }
    Set-ItemProperty -Path $k -Name Shell -Value "`"$hmi`" --fullscreen --shell"
    if (Get-ScheduledTask -TaskPath $tpath -TaskName 'tec_hmi' -ErrorAction SilentlyContinue) {
        Unregister-ScheduledTask -TaskPath $tpath -TaskName 'tec_hmi' -Confirm:$false
    }
}

# 防火墙：放行别的电脑连控制核心（PC 上的 Helm 走 TCP 连进来，缺省端口 5020）。
# 不放行的话能 ping 通、核心也在监听，就是连不上，Helm 也扫不到（用户 2026-12-24 现场撞上）。
# 普通程序靠的是 Windows 第一次弹的「是否允许访问网络」那个窗口；这里界面是全屏的外壳，窗口被挡在后面没人点。
# 那个窗口被关掉 / 点了取消，系统还会给这个程序记一条「阻止」，阻止比放行优先，所以先把那种删掉。
# 按程序放行，不按端口：通信设置页改了监听端口不用回来改规则。程序换了文件夹要重装（和上面的任务一样）。
# 防火墙服务停着、或者被别的安全软件接管时这几句会失败：不拦着装，装完说一声
$fw = ''
try {
    Get-NetFirewallApplicationFilter -ErrorAction SilentlyContinue | Where-Object { $_.Program -ieq $core } |
        Get-NetFirewallRule -ErrorAction SilentlyContinue |
        Where-Object { $_.Action -eq 'Block' -and $_.Direction -eq 'Inbound' } | Remove-NetFirewallRule
    Get-NetFirewallRule -DisplayName $fwName -ErrorAction SilentlyContinue | Remove-NetFirewallRule
    New-NetFirewallRule -DisplayName $fwName -Description '放行别的电脑连触摸屏的控制核心 tec_core（PC 上的 Helm）。由 install-autostart.bat 加的，uninstall-autostart.bat 会删掉' `
        -Direction Inbound -Action Allow -Program $core -Protocol TCP -Profile Any | Out-Null
    $fw = 'ok'
} catch { $fw = $_.Exception.Message }

Write-Host ''
Write-Host '装好了。' -ForegroundColor Green
Write-Host "  登录的账号：$user"
Write-Host "  程序：      $dir"
Write-Host "  数据目录：  $data （$why）"
foreach ($o in $others) { Write-Host "              另外还有一处也有数据，没有用它：$o" -ForegroundColor Yellow }
if ($fw -eq 'ok') { Write-Host '  防火墙：    已放行别的电脑连控制核心（PC 上的 Helm 能扫到、能连进来）' }
else { Write-Host "  防火墙：    没设成（$($fw)）。PC 连不上时，在 Windows 防火墙或安全软件里手动放行 tec_core.exe" -ForegroundColor Yellow }
Write-Host ''
if ($Desktop) {
    Write-Host '下次这个账号登录 Windows 时，控制核心和界面会自己起来（先出桌面，再出界面）。'
} else {
    Write-Host '下次这个账号登录 Windows 时直接进界面，不出桌面；控制核心在后面自己起来。'
    Write-Host '要用桌面：在界面的 设置 → 退出 里退出界面，桌面会自己出来。' -ForegroundColor Yellow
    Write-Host '万一登录后是黑屏（界面没起来）：按 Ctrl+Alt+Del → 任务管理器 → 文件 → 运行新任务，' -ForegroundColor Yellow
    Write-Host "  输入 explorer 回车把桌面叫出来，再双击 uninstall-autostart.bat 取消。" -ForegroundColor Yellow
}
Write-Host '还要做一件事：让 Windows 开机自动登录，不然停在输密码那一屏，程序不会启动。'
Write-Host '  按 Win+R，输入 netplwiz，去掉「要使用本计算机，用户必须输入用户名和密码」的勾。'
Write-Host '数据目录不对的话：任务计划程序 → 任务计划程序库 → TEC → tec_core → 属性 → 操作，改 --data 后面的路径。'
Write-Host '程序换了文件夹要重装一遍（任务里记的是现在这个位置）。取消自启动：双击 uninstall-autostart.bat。'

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

# 数据目录：以前装过就接着用原来那个（重装不该把数据换个地方），没装过就给一个缺省，让人确认
$data = Join-Path $dir 'data'
$old = Get-ScheduledTask -TaskPath $tpath -TaskName 'tec_core' -ErrorAction SilentlyContinue
if ($old -and $old.Actions[0].Arguments -match '--data\s+"([^"]+)"') { $data = $Matches[1] }
Write-Host ''
Write-Host '数据目录：每一炉的记录、配方、设置、账号都存在这里。'
Write-Host '一直在用的那个目录必须填对，填错了开机会像一台新机器（配方和记录都看不到，东西其实还在原来的目录里）。'
$typed = Read-Host "直接回车 = $data ；要换就输入完整路径"
if ($typed.Trim()) { $data = $typed.Trim().Trim('"') }
$data = $data.TrimEnd('\')                 # 结尾的反斜杠后面紧跟引号，会把引号吃掉
if ($data -notmatch '^[A-Za-z]:\\') { Stop-Here "要写完整路径（比如 D:\TecData），不能写相对路径：$data" }
New-Item -ItemType Directory -Force -Path $data | Out-Null

# 一直开着的程序：不限运行时间、用电池也照样启动、已经开着就不再开第二个
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
            -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew

# 控制核心：最高权限（不弹 UAC）
$a = New-ScheduledTaskAction -Execute $core -Argument "--data `"$data`"" -WorkingDirectory $dir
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
Write-Host "  数据目录：  $data"
Write-Host ''
Write-Host '下次这个账号登录 Windows 时，控制核心和界面会自己起来。'
Write-Host '还要做一件事：让 Windows 开机自动登录，不然停在输密码那一屏，程序不会启动。'
Write-Host '  按 Win+R，输入 netplwiz，去掉「要使用本计算机，用户必须输入用户名和密码」的勾。'
Write-Host '程序换了文件夹要重装一遍（任务里记的是现在这个位置）。取消自启动：双击 uninstall-autostart.bat。'

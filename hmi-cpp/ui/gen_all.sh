#!/bin/sh
# 把 ui/design 里的设计稿全部重新翻成界面代码（两种缩放各一份）。加了新页面就在下面这行加名字。
#   ./gen_all.sh ui/tools/shot
# 出图工具的源码是 ui/tools/shot.swift（swiftc -O ui/tools/shot.swift -o ui/tools/shot），固定按 2 倍出图，和接的是什么屏无关。
# 要跑八九分钟。
set -e
cd "$(dirname "$0")/.."
PAGES="Ctl Ctl_2 ChTrend ChTrend_2 Safety Safety_2 Export Export_2 Pid Pid_2 Sys Comm Net CommDlg CommScan CommScanRun CertDlg ExitDlg LangDlg AlarmDlg AlarmListDlg NoLink Boot Login UserMenuDlg Files Main Scheme Trends KeypadDlg TextDlg Seq Seq_2 StepDlg SeqTempPart SeqRefluxPart SeqWaitPart SeqStirPart SeqDosePart SeqPhPart SeqCryPart SeqPausePart SeqEditDlg SignDlg CryViewPart CryEditPart FxMain FxCtl FxCtl2 FxIcon"
python3 ui/tools/gen.py ui/design "$1" 2 $PAGES
python3 ui/tools/gen.py ui/design "$1" 1 $PAGES > /dev/null

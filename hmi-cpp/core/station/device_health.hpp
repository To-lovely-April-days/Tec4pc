// 一台设备这会儿通不通。
//
// 开机那一刻连没连上，RealDevices 已经记了一份（「通信设置」页上每行的状态就是它）。可那是开机的事：
// 跑着跑着线松了、设备断电、串口被别人占了，那份记录还写着「正常」——现场遇到的就是这个，
// 自整定做着，冷水机和几台别的不答话了，屏上一句话都没有（用户 2026-11-30）。
//
// 「现在通不通」只有硬件那一层知道：各台设备「读不到就先晾一会儿再问」的门在它手里（见 util/flaky.hpp）。
// 所以从那一层往上报，控温节拍每拍收一次，该报警的报警、该显示的显示。
// key 和「通信设置」里的设备键一样（rd105 / chiller / tr / ph1 / ph2 / stir1 / stir2 / feed），
// 界面和 PC 拿它去配设备名
#pragma once
#include <string>
#include <vector>

namespace tec {

struct DeviceHealth {
    std::string key;
    bool ok = true;
    std::string why;      // 不通的时候上一次读不到的原因。技术性的话，进控制台和记录，不进要翻译的句子
};

}  // namespace tec

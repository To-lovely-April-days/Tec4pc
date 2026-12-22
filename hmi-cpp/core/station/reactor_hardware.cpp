#include "reactor_hardware.hpp"
#include "../../drivers/chiller.hpp"
#include "../../drivers/io8r.hpp"
#include "../../drivers/rd105.hpp"
#include "../../drivers/yudian.hpp"
#include <cmath>

namespace tec {

RealReactorHardware::RealReactorHardware(Rd105& rd, Io8r& io, YudianProbe* yudian, Chiller* chiller, const DoMap& map)
    : rd_(rd), io_(io), yudian_(yudian), chiller_(chiller), map_(map) {}

void RealReactorHardware::relay(int index, bool closed) { io_.set_relay(index, closed); }   // 只许一路一路写，见 DoMap 的说明

ReactorReadings RealReactorHardware::read() {
    ReactorReadings r;
    Rd105Snapshot s;
    // 温控器读不到照旧往上抛（Station 连着几拍收不到就停控）。这里只多记一句「通不通」，
    // 好让「通信设置」页上温控器那一行说的是现在的事，不是开机那一刻的事
    try { s = rd_.read_snapshot(); rd_ok_ = true; rd_why_.clear(); }
    catch (const std::exception& e) { rd_ok_ = false; rd_why_ = e.what(); throw; }
    r.tj[0] = s.temp_c[0]; r.tj[1] = s.temp_c[1]; r.board_c = s.internal_c;
    if (yudian_ && gate_tr_.resting()) {
        r.problem = std::string("釜内探头读不到：") + gate_tr_.why();
    } else if (yudian_) {
        try {
            const auto v = yudian_->read();
            gate_tr_.ok();
            for (int ch = 0; ch < 2; ch++) {
                if (v[ch].value && !v[ch].sensor_fault) r.tr[ch] = *v[ch].value;
                else if (v[ch].problem) r.problem += (r.problem.empty() ? "" : "；") + std::string("釜内探头 ") + (ch == 0 ? "A" : "B") + "：" + *v[ch].problem;
            }
        } catch (const std::exception& e) {
            // 釜内探头读不到不该让夹套也跟着没读数：夹套那一路是温控器给的，照常返回
            gate_tr_.failed(e.what());
            r.problem = std::string("釜内探头读不到：") + e.what();
        }
    }
    if (chiller_) {
        if (coolant_tick_++ % 4 == 0 && !gate_coolant_.resting()) {
            try { coolant_ = chiller_->read_liquid_temp(); gate_coolant_.ok(); }
            catch (const std::exception& e) { coolant_.reset(); gate_coolant_.failed(e.what()); }   // 读不到就是没有这个数：不拿旧值充数，也不因此影响控温
        } else if (gate_coolant_.resting()) coolant_.reset();
        r.coolant_c = coolant_;
    }
    return r;
}

// 哪几台现在不通。只报接了的那几台：没配冷水机 / 没配釜内探头的，指针是空的，不该在表上说它「中断」
std::vector<DeviceHealth> RealReactorHardware::health() const {
    std::vector<DeviceHealth> out;
    out.push_back({"rd105", rd_ok_, rd_why_});
    if (yudian_) out.push_back({"tr", !gate_tr_.down(), gate_tr_.why()});
    if (chiller_) out.push_back({"chiller", !gate_coolant_.down(), gate_coolant_.why()});
    return out;
}

void RealReactorHardware::output_off(int ch) {
    enabled_[ch] = -1;
    rd_.set_duty_percent(ch + 1, 0);
    rd_.set_enable(ch + 1, false);
    enabled_[ch] = 0;
}

void RealReactorHardware::begin_control(int ch) {
    const int c = ch + 1;
    // 不一定是从停着开始的：正在制冷时又开始一次，TEC 继电器还合着、还在出力。先关输出，等够 1 s 再动继电器；
    // 哪只合着要记住，不能当成「都断着」——当成都断着的话，下面直接去合加热棒，两只就同时合上了
    if (side_[ch] != -1 || enabled_[ch] != 0) {
        output_off(ch);
        settle_[ch] = 2;
    }
    // 次序照原来的程序：先把模式切到「上位机给占空比」，占空比清 0，再开输出——反过来的话输出一开就带着上一次留在设备里的占空比
    rd_.set_mode(c, 3);
    rd_.set_duty_percent(c, 0);
    rd_.set_power_mode(c, 2);
}

void RealReactorHardware::apply(int ch, const ChannelCommand& cmd) {
    const int c = ch + 1;
    // 1) 要关输出的先关：扳继电器之前输出必须是关的，继电器不带载切换
    // 等 1 s 从真关掉的那一拍算起：第一次没写成、下一拍才关掉的话，上面算好的那 1 s 已经过去一半了
    if (!cmd.output_on && enabled_[ch] != 0) { output_off(ch); settle_[ch] = 2; }
    if (settle_[ch] > 0) { settle_[ch]--; return; }      // 刚关的输出，还没等够 1 s
    // 2) 继电器跟着命令的那一侧走。先断旧的、再合新的：加热棒和 TEC 两只从不同时合着
    const int want = cmd.side == HeatSide::Heater ? 0 : 1;
    if (side_[ch] != want) {
        if (enabled_[ch] != 0) { output_off(ch); settle_[ch] = 1; return; }   // 兜底：正常走不到这里（换边之前命令里先有 1 s 关输出）
        const int was = side_[ch];
        side_[ch] = -2;          // 写到一半没答话，就不知道到底合没合：下次两只都先断一遍
        if (was == 0 || was == -2) relay(map_.heater[ch], false);
        if (was == 1 || was == -2) relay(map_.tec[ch], false);
        relay(want == 0 ? map_.heater[ch] : map_.tec[ch], true);
        side_[ch] = want;
    }
    // 3) 该开输出的开，然后写这一拍的占空比
    if (cmd.output_on) {
        if (enabled_[ch] != 1) { enabled_[ch] = -1; rd_.set_duty_percent(c, 0); rd_.set_enable(c, true); enabled_[ch] = 1; }
        // TEC 制冷要先通够 5 s 水。上面算的时候是按「阀已经开了」计时的，继电器模块要是晚了几拍才答话，这里按真开了的时刻把关
        rd_.set_duty_percent(c, want == 1 && cmd.device_duty > 0 && water_ticks_ < 11 ? 0 : cmd.device_duty);
    }
}

void RealReactorHardware::end_control(int ch) {
    output_off(ch);
    settle_[ch] = 1;             // 紧接着又开始的话，也要等够 1 s 才合继电器
    // 不控温就把这一路的两只都断开（用户定的：不常合）。无论记着的状态是什么都各写一遍，防止记的和实际的不一样
    side_[ch] = -2;
    relay(map_.heater[ch], false);
    relay(map_.tec[ch], false);
    side_[ch] = -1;
}

void RealReactorHardware::set_water(bool valve_open, bool chiller_run) {
    // 开：先开阀再开冷水机；关：先停冷水机，阀由上面的执行机构层等冷水机停稳了再让关（冷水机转着关阀会憋泵）
    if (valve_open && valve_ == 1) water_ticks_++;
    if (valve_open && valve_ != 1) { valve_ = -2; water_ticks_ = 0; relay(map_.water, true); valve_ = 1; water_ticks_ = 1; }
    // 冷水机这一句写不出去的时候要晾着它，不能每拍重来：写一次不通要等满超时加重试（300×2），
    // 而 chiller_run_ 又只有写成了才记下来——于是每一拍都重写、每一拍都白等六百毫秒，
    // 整个核心就被它拖慢，屏上点什么都像死了（用户 2026-11-27：启用冷水机重启之后非常卡顿）。
    // 和读水温用同一条规矩：连着几次不通就认定它这会儿不在，隔一阵再试
    // 但刚变过的那一下不晾；要停的时候没停成，头十来秒里每 2 s 再试一次：读水温连着不通也会让它晾着，
    // 那时候要停冷水机，晾完 30 s 才停，刚好和关阀撞在同一拍
    const int want = chiller_run ? 1 : 0;
    if (want != chiller_want_) { chiller_tries_ = want == 0 ? 6 : 1; chiller_next_ = 0; chiller_want_ = want; }
    if (chiller_next_ > 0) chiller_next_--;
    if (chiller_ && want != chiller_run_ && (chiller_tries_ > 0 ? chiller_next_ == 0 : !gate_coolant_.resting())) {
        if (chiller_tries_ > 0) { chiller_tries_--; chiller_next_ = 4; }
        chiller_run_ = -1;
        try {
            if (chiller_run) chiller_->start(); else chiller_->stop();
            chiller_run_ = want;
            if (want == 0 && valve_ == -1) boot_wait_ = 60;      // 刚开机、上一次留下的冷水机到这会儿才停成：30 s 从现在算起
            gate_coolant_.ok();
        } catch (const std::exception& e) {
            gate_coolant_.failed(e.what());     // 这一拍就算了：冷水机不转，水阀照样是开的，TEC 那边不受影响
        }
    }
    // 程序刚起来还没写过水阀：上一次要是被杀掉的，冷水机可能到上面那一句才停。等它停稳（30 s）再写关阀；
    // 阀本来就关着的话，这段时间里不去动它，也就不会白开一次
    if (!valve_open && valve_ == -1 && !boot_checked_) {
        boot_checked_ = true;
        try { if (!io_.read_relays()[map_.water]) valve_ = 0; } catch (const std::exception&) {}     // 读回来本来就关着：不用等
    }
    if (!valve_open && valve_ == -1 && boot_wait_ > 0) { boot_wait_--; return; }
    if (!valve_open && valve_ != 0) { valve_ = -2; water_ticks_ = 0; relay(map_.water, false); valve_ = 0; }
}

}  // namespace tec

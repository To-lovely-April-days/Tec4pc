// 开机启动画面（设计稿 Boot，用户 2026-12-03 定的样子，会动的样稿在 ui/design/草稿_开机启动画面/启动动画.html）。
// 这个文件直接嵌在 main.cpp 的 App 里面。
//
// 为什么要有这一屏：界面程序一起来就开始刷新，可头几拍还没等到控制核心的第一次答复，
// 原来这时候就判成「没连上」，于是每次开机都先闪一下那张警告再进登录页（用户 2026-12-03）。
// 现在刚起来、从没连上过的这一段先放这一屏；连上了就进去，等了 kBootWaitMs 还没连上才说「还没连上」。
// 跑着跑着断开的不走这里，照旧立刻报。
//
// 设计稿画的是全部落定以后的样子，会动的部分在这儿做：
//   公司名十二个字乱序从上面掉下来、落地弹一下、各自翻一圈 → logo 弹出来、红线划开、「合成工作站」淡出来
//   → 五根小柱子高低起伏（一直动到离开这一屏）+「正在启动，请稍候」。
// 只用了「挪位置、横向压扁、变淡、改高度」这几样，没有斜线和圆弧——现场那台 Windows 上 LVGL 画不出斜线。
Page boot;
bool boot_on = false;                                   // 这一屏正挂着
std::chrono::steady_clock::time_point boot_t0{};
struct BootBar { lv_obj_t* o = nullptr; int y = 0, h = 0; };
BootBar boot_bars[5];

// 时间表（毫秒），和样稿 build.py 里的是同一套数
static constexpr int kBootGap = 110, kBootFall = 620, kBootFlip = 500, kBootT0 = 150;
static constexpr int kBootNameEnd = kBootT0 + kBootGap * 11 + kBootFall + kBootFlip;     // 最后一个字翻完
static constexpr int kBootIntroMs = kBootNameEnd + 1300;      // 柱子和「正在启动」也出来了：动画至少放到这儿，不然核心早就好了的时候只看得到半截
static constexpr int kBootWaitMs = 20000;                     // 等这么久还没连上，才换成「还没连上」那一屏（核心开机要连设备、开端口，慢的时候十来秒）

static void boot_anim(lv_obj_t* o, int delay, int dur, int32_t from, int32_t to, lv_anim_exec_xcb_t cb, lv_anim_path_cb_t path = lv_anim_path_linear) {
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, o);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, static_cast<uint32_t>(dur));
    lv_anim_set_delay(&a, static_cast<uint32_t>(delay));
    lv_anim_set_path_cb(&a, path);
    lv_anim_set_exec_cb(&a, cb);
    lv_anim_start(&a);                                  // 开始值是立刻写上去的（还在等 delay 的时候就是那个样子）
}

void boot_start() {
    if (!boot.scr) {
        for (const PageDef& d : kPages) if (std::string(d.name) == "Boot") {
            boot.scr = lv_obj_create(nullptr);
            lv_obj_remove_style_all(boot.scr);
            lv_obj_remove_flag(boot.scr, LV_OBJ_FLAG_SCROLLABLE);
            boot.ui = std::make_unique<Ui>();
            d.build(boot.scr, *boot.ui);
        }
        if (!boot.scr) return;
    }
    Ui& u = *boot.ui;
    // 动之前先在内存里把这一屏整个画一遍（这会儿还是设计稿上全部落定的样子）。
    // 字形和 logo 那张图都是头一次画到才现算、现解码的：不先画这一遍，每个字头一回掉进屏幕、logo 弹出来的那一下
    // 都要卡一卡，看着一顿一顿的（用户 2026-12-03 在真机上看到的）
    if (lv_draw_buf_t* shot = lv_snapshot_take(boot.scr, LV_COLOR_FORMAT_XRGB8888)) lv_draw_buf_destroy(shot);
    lv_screen_load(boot.scr);
    boot_pace(true);
    boot_on = true;
    boot_t0 = std::chrono::steady_clock::now();

    // 公司名：第几个落下来的是哪个字。写死的一种乱序——每次开机一个样，看着是设计过的，不是随机闪
    static const int order[12] = {5, 0, 9, 3, 11, 7, 1, 10, 4, 8, 2, 6};
    for (int k = 0; k < 12; k++) {
        const std::string id = "bt.c." + std::to_string(order[k]);
        lv_obj_t* box = u.box(id);                      // 动的是外面那个框（字是它的孩子）：直接动字的话，掉在框外面的那一段会被框裁掉
        if (!box) continue;
        const int d = kBootT0 + k * kBootGap;
        // 落：加速掉到底，弹起一小下，再落稳
        boot_anim(box, d, kBootFall, 0, 1000, [](void* o, int32_t v) {
            int y;
            if (v < 620) y = -470 + 470 * v / 620 * v / 620;
            else if (v < 800) { const int q = 180 - (v - 620); y = -26 + 26 * q / 180 * q / 180; }
            else { const int q = v - 800; y = -26 + 26 * q / 200 * q / 200; }
            lv_obj_set_style_translate_y(static_cast<lv_obj_t*>(o), y * UI_SCALE, 0);
        });
        // 翻：横向压成一条线再放开，中间那一下换成 logo 的红色，看着像翻过一面
        lv_obj_set_style_transform_pivot_x(box, lv_pct(50), 0);
        boot_anim(box, d + kBootFall, kBootFlip, 0, 1000, [](void* o, int32_t v) {
            lv_obj_t* b = static_cast<lv_obj_t*>(o);
            const int away = v < 500 ? v : 1000 - v;                 // 0 正对着 … 500 侧过去了
            const int s = 256 - 250 * away / 500;                    // 不压到 0：宽度是 0 的一层有的机器上会画出一条竖线毛边
            lv_obj_set_style_transform_scale_x(b, v >= 1000 ? 256 : s, 0);
            if (lv_obj_t* lab = lv_obj_get_child(b, 0))
                lv_obj_set_style_text_color(lab, lv_color_mix(lv_color_hex(0xE60012), lv_color_hex(0x231815), static_cast<uint8_t>(255 * away / 500)), 0);
        }, lv_anim_path_ease_in_out);
    }

    // logo：字落定的时候在上面弹出来（先出 logo 的话字会从它身上穿过去，乱）
    if (lv_obj_t* logo = u.box("bt.logo")) {
        boot_anim(logo, kBootNameEnd - 150, 550, 210, 256, [](void* o, int32_t v) { lv_image_set_scale(static_cast<lv_obj_t*>(o), static_cast<uint32_t>(v)); }, lv_anim_path_overshoot);
        boot_anim(logo, kBootNameEnd - 150, 300, 0, 255, [](void* o, int32_t v) { lv_obj_set_style_image_opa(static_cast<lv_obj_t*>(o), static_cast<lv_opa_t>(v), 0); });
    }
    // 红线：从中间往两边划开
    if (lv_obj_t* bar = u.box("bt.bar")) {
        lv_obj_update_layout(boot.scr);
        static int cx, full;                            // 这一屏整个程序只有一张，记成静态的省得给动画另外带数据
        full = lv_obj_get_width(bar); cx = lv_obj_get_x(bar) + full / 2;
        boot_anim(bar, kBootNameEnd + 300, 400, 0, 1000, [](void* o, int32_t v) {
            const int w = full * v / 1000;
            lv_obj_set_width(static_cast<lv_obj_t*>(o), w); lv_obj_set_x(static_cast<lv_obj_t*>(o), cx - w / 2);
        }, lv_anim_path_ease_out);
    }
    // 两行字：往上浮一点、同时显出来
    auto fade_in = [&](const char* id, int delay) {
        lv_obj_t* box = u.box(id);
        if (!box) return;
        boot_anim(box, delay, 500, 0, 255, [](void* o, int32_t v) {
            lv_obj_t* b = static_cast<lv_obj_t*>(o);
            lv_obj_set_style_translate_y(b, (255 - v) * 10 * UI_SCALE / 255, 0);
            if (lv_obj_t* lab = lv_obj_get_child(b, 0)) lv_obj_set_style_text_opa(lab, static_cast<lv_opa_t>(v), 0);
        }, lv_anim_path_ease_out);
    };
    fade_in("bt.sub", kBootNameEnd + 400);
    fade_in("bt.tip", kBootNameEnd + 800);

    // 五根小柱子：先显出来，然后一直高低起伏，一根比一根晚 0.12 秒
    lv_obj_update_layout(boot.scr);
    for (int i = 0; i < 5; i++) {
        lv_obj_t* o = u.box("bt.b." + std::to_string(i));
        boot_bars[i] = BootBar{o, o ? lv_obj_get_y(o) : 0, o ? lv_obj_get_height(o) : 0};
        if (o) boot_anim(o, kBootNameEnd + 650, 500, 0, 255, [](void* b, int32_t v) { lv_obj_set_style_bg_opa(static_cast<lv_obj_t*>(b), static_cast<lv_opa_t>(v), 0); });
    }
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, boot.scr);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_duration(&a, 1000);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_user_data(&a, this);
    lv_anim_set_custom_exec_cb(&a, [](lv_anim_t* an, int32_t v) {
        App* self = static_cast<App*>(lv_anim_get_user_data(an));
        for (int i = 0; i < 5; i++) {
            const BootBar& b = self->boot_bars[i];
            if (!b.o) continue;
            // 高度在三成和十成之间来回，上下对称地长（中线不动）。三角波过一遍「慢进慢出」，和样稿的节奏一样
            const int ph = ((v - 120 * i) % 1000 + 1000) % 1000;
            const int up = ph < 500 ? ph : 1000 - ph;                               // 0 … 500 … 0
            const int e = lv_bezier3(up * 1024 / 500, 0, 430, 594, 1024);          // LVGL 自己那条 ease-in-out 的四个点
            const int h = b.h * (300 + 700 * e / 1024) / 1000;
            lv_obj_set_height(b.o, h); lv_obj_set_y(b.o, b.y + (b.h - h) / 2);
        }
    });
    lv_anim_start(&a);
}

// 这一屏挂着的时候画得密一点：平时一秒画 30 回（LV_DEF_REFR_PERIOD = 33 ms），页面上只有数字在跳，够了；
// 可字往下掉是整段连续的动作，30 回看得出一格一格的。挂着时改成 60 回，离开时改回去（平时不白费那一倍的力气）
void boot_pace(bool fast) {
    const uint32_t ms = fast ? 16 : LV_DEF_REFR_PERIOD;
    if (lv_display_t* d = lv_display_get_default()) if (lv_timer_t* t = lv_display_get_refr_timer(d)) lv_timer_set_period(t, ms);
    if (lv_timer_t* t = lv_anim_get_timer()) lv_timer_set_period(t, ms);
}

// 字还在掉、logo 还没出齐的那一段：主循环这时候不去问核心（见 main() 里 poll 那一行）
bool boot_intro() const {
    return boot_on && std::chrono::steady_clock::now() - boot_t0 < std::chrono::milliseconds(kBootNameEnd + 900);
}

// 每次刷新问一下：这一屏还要不要接着挂。have = 已经拿到核心的状态了
bool boot_hold(bool have) const {
    const long ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - boot_t0).count());
    return ms < kBootIntroMs || (!have && ms < kBootWaitMs);
}

// 离开这一屏：回到原来该显示的那一页，这一屏删掉（只用这一次，不留着占内存）
void boot_end() {
    boot_on = false;
    boot_pace(false);
    auto it = pages.find(cur);
    if (it != pages.end() && it->second.scr) lv_screen_load(it->second.scr);
    if (boot.scr) {
        lv_anim_delete(boot.scr, nullptr);
        for (BootBar& b : boot_bars) b = BootBar{};
        lv_obj_delete_async(boot.scr);                  // 正挂着的那一屏不能当场删：LVGL 换上新的之前还要碰它一次
        boot.scr = nullptr;                             // boot.ui 留着不动：里面只是一张地址表，对象真删掉之前不能先扔
    }
}

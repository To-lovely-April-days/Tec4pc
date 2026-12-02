// 提示类弹窗：一个大图标 + 几行字，直接浮在压暗的画面上，不垫白卡（用户 2026-12-02 定的样子，
// 样稿在 ui/design/草稿_提示弹窗/）。这个文件直接嵌在 main.cpp 的 App 里面。
//
// 这里有两样东西：
//   一、图标的动效（报警弹窗、退出弹窗、下面那张通用提示都用）：图标蹦出来，外面一圈光一下一下往外扩。
//       设计稿画不出会动的东西，所以这一圈光是在这儿用 LVGL 的圆叠上去的。
//   二、通用提示 SignDlg：命令被拒 / 做成了 / 操作前问一句。原来被拒只在页面角落写一行红字，
//       做成了什么都不说——人常常不知道刚才那一下到底算不算数。

// ── 图标的动效 ──
struct SignFx { lv_obj_t* icon = nullptr; lv_obj_t* halo = nullptr; int cx = 0, cy = 0; };
std::map<lv_obj_t*, SignFx> sign_fx;      // 按弹窗记：每个弹窗一圈光

static const char* sign_img(const char* kind) {
    static std::string s;
    s = std::string("A:assets/img/fx_sg") + kind + "_" + std::to_string(UI_SCALE) + ".png";
    return s.c_str();
}

// 弹窗每次从藏着变成露出来（或者换了一种图标）叫一次。color = 那圈光的颜色
void sign_fx_start(lv_obj_t* scr, Ui& u, const char* icon_id, uint32_t color) {
    lv_obj_t* icon = u.box(icon_id);
    if (!scr || !icon) return;
    SignFx& f = sign_fx[scr];
    if (!f.halo) {
        f.icon = icon;
        lv_obj_update_layout(scr);
        f.cx = lv_obj_get_x(icon) + lv_obj_get_width(icon) / 2;
        f.cy = lv_obj_get_y(icon) + lv_obj_get_height(icon) / 2 + 6 * UI_SCALE;      // 三角形的重心比外框的正中低一点
        f.halo = lv_obj_create(lv_obj_get_parent(icon));
        lv_obj_remove_style_all(f.halo);
        lv_obj_remove_flag(f.halo, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
        lv_obj_set_style_radius(f.halo, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(f.halo, 5 * UI_SCALE, 0);
        lv_obj_move_to_index(f.halo, lv_obj_get_index(icon));       // 垫在图标后面，但在暗色罩子前面
        // 换语言会把弹窗拆了重搭：拆的时候把这条记录也擦掉，不然新弹窗碰巧拿到同一个地址就接着用旧的指针
        lv_obj_add_event_cb(scr, [](lv_event_t* e) { static_cast<App*>(lv_event_get_user_data(e))->sign_fx.erase(static_cast<lv_obj_t*>(lv_event_get_target(e))); }, LV_EVENT_DELETE, this);
        // 一圈光：从贴着图标那么大扩到外面，边扩边淡，周而复始。用「圆变大」做，不用缩放图片——
        // 圆是 LVGL 直接画的，哪台机器上都一样
        lv_anim_t a; lv_anim_init(&a);
        lv_anim_set_var(&a, f.halo);
        lv_anim_set_values(&a, 0, 1000);
        lv_anim_set_duration(&a, 1400);
        lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_set_user_data(&a, this);
        lv_anim_set_custom_exec_cb(&a, [](lv_anim_t* an, int32_t v) {
            App* self = static_cast<App*>(lv_anim_get_user_data(an));
            lv_obj_t* h = static_cast<lv_obj_t*>(an->var);
            lv_obj_t* dlg = lv_obj_get_parent(h);
            while (dlg && !self->sign_fx.count(dlg)) dlg = lv_obj_get_parent(dlg);
            if (!dlg || lv_obj_has_flag(dlg, LV_OBJ_FLAG_HIDDEN)) return;         // 弹窗藏着：不动它，省得白白重画
            const SignFx& fx = self->sign_fx[dlg];
            const int r = (58 + 46 * v / 1000) * UI_SCALE;
            lv_obj_set_size(h, 2 * r, 2 * r);
            lv_obj_set_pos(h, fx.cx - r, fx.cy - r);
            lv_obj_set_style_border_opa(h, static_cast<lv_opa_t>(150 * (1000 - v) / 1000), 0);
        });
        lv_anim_start(&a);
    }
    lv_obj_set_style_border_color(f.halo, lv_color_hex(color), 0);
    // 图标蹦出来：从小到大，冲过头一点再回来
    lv_anim_delete(icon, nullptr);
    lv_anim_t p; lv_anim_init(&p);
    lv_anim_set_var(&p, icon);
    lv_anim_set_values(&p, 96, 256);
    lv_anim_set_duration(&p, 380);
    lv_anim_set_path_cb(&p, lv_anim_path_overshoot);
    lv_anim_set_exec_cb(&p, [](void* o, int32_t v) { lv_image_set_scale(static_cast<lv_obj_t*>(o), static_cast<uint32_t>(v)); });
    lv_anim_start(&p);
}

// ── 通用提示 ──
Page signdlg;
struct SignView {
    std::function<void()> yes;                               // 点了第二个键（「接好了，开始」那种）要做的事
    std::chrono::steady_clock::time_point until{};           // 自己消失的时刻
    bool timed = false, buttons = false;
} sgv;

void sign_hide() { if (signdlg.scr) lv_obj_add_flag(signdlg.scr, LV_OBJ_FLAG_HIDDEN); sgv.timed = false; sgv.yes = nullptr; }

// kind：no 被拒 / ok 做成了 / warn 先问一句。b1、b2 都空着 = 不带键，过 auto_ms 自己消失（点一下也消失）。
// 各句都是「整句」，这里过词表；带数的句子先在外面用 ui::fmt 拼好，raw 传 true
void sign_show(const char* kind, const std::string& title, const std::string& main, const std::string& sub,
               const std::string& b1 = "", const std::string& b2 = "", std::function<void()> yes = nullptr, int auto_ms = 0, bool raw = false) {
    if (!signdlg.scr) {
        signdlg.scr = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(signdlg.scr);
        lv_obj_set_size(signdlg.scr, W, H);
        lv_obj_add_flag(signdlg.scr, LV_OBJ_FLAG_CLICKABLE);
        signdlg.ui = std::make_unique<Ui>();
        signdlg.ui->on_action = [this](const std::string& a) { action(a); };
        for (const PageDef& d : kPages) if (std::string(d.name) == "SignDlg") { d.build(signdlg.scr, *signdlg.ui); lv_obj_update_layout(signdlg.scr); }
    }
    if (!signdlg.ui) return;
    Ui& u = *signdlg.ui;
    const std::string k = kind;
    if (lv_obj_t* ic = u.box("sg.icon")) lv_image_set_src(ic, sign_img(kind));
    auto put = [&](const char* id, const std::string& s) { if (raw) u.set_text_raw(id, s); else u.set_text(id, s); };
    u.set_text("sg.title", title); put("sg.main", main); put("sg.sub", sub);
    // 当中那句可能是核心给的一长句理由：一行放不下就在这一行的宽度里折行、居中。
    // 折成两行会压到下面那一行说明的位置——带说明的（先问一句那种）话都是这里自己写的，短，不会折
    if (lv_obj_t* l = u.label("sg.main")) {
        const int room = 1040 * UI_SCALE;
        const bool wide = label_w(l) > room;
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        if (wide) { lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_width(l, room); lv_obj_set_x(l, 0); }
        else lv_obj_set_width(l, LV_SIZE_CONTENT);
    }
    sgv.buttons = !b1.empty() || !b2.empty();
    u.set_text("sg.meta", sgv.buttons ? "" : "点任意处关闭");
    u.show("sg.b1", !b1.empty()); u.show("sg.b2", !b2.empty());
    if (!b1.empty()) u.set_text("sg.b1", b1);
    if (!b2.empty()) u.set_text("sg.b2", b2);
    sgv.yes = std::move(yes);
    sgv.timed = !sgv.buttons;
    sgv.until = std::chrono::steady_clock::now() + std::chrono::milliseconds(auto_ms > 0 ? auto_ms : k == "ok" ? 1800 : 3200);
    lv_obj_remove_flag(signdlg.scr, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(signdlg.scr);
    // 报警比什么都要紧：它要是正开着，还是它在最上面
    if (aldlg.scr && !lv_obj_has_flag(aldlg.scr, LV_OBJ_FLAG_HIDDEN)) lv_obj_move_foreground(aldlg.scr);
    sign_fx_start(signdlg.scr, u, "sg.icon", k == "ok" ? 0x7AC943 : 0xFFC400);
}

// 命令没做成：原因是核心或者页面给的一整句话
void sign_refused(const std::string& why, bool raw = true) { if (!why.empty()) sign_show("no", "没有执行", why, "", "", "", nullptr, 0, raw); }
// 做成了
void sign_done(const std::string& title, const std::string& main = "", bool raw = false) { sign_show("ok", title, main, "", "", "", nullptr, 0, raw); }

// 每一拍看一眼：到点了就收
void sign_tick() {
    if (sgv.timed && signdlg.scr && !lv_obj_has_flag(signdlg.scr, LV_OBJ_FLAG_HIDDEN) && std::chrono::steady_clock::now() >= sgv.until) sign_hide();
}

bool sign_action(const std::string& a) {
    if (a.rfind("sg:", 0) != 0) return false;
    if (a == "sg:tap") { if (!sgv.buttons) sign_hide(); return true; }      // 带键的那种点外面不走：要么这个要么那个
    if (a == "sg:b1") { sign_hide(); return true; }
    if (a == "sg:b2") { auto f = std::move(sgv.yes); sign_hide(); if (f) f(); return true; }
    return true;
}

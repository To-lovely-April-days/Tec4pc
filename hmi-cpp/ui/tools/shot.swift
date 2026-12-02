import Cocoa
import WebKit
// 用法：shot <html 路径> <输出 png 路径> [宽] [高]
// 在离屏的 WebKit 里打开设计稿页面，拍一张图。ui/tools/gen.py 用它来裁图标和图片。
//
// 出来的图固定是「每个设计稿像素 2×2 个点」（1280×720 的稿子出 2560×1440），不管这台电脑接的是什么屏。
// 为什么要固定：原来那个出图工具是跟着屏幕的倍数走的，接着高分屏时出 2 倍、换成普通外接屏（或者屏幕睡了）
// 就出 1 倍；gen.py 按 2 倍的坐标去裁，裁出来全是错位的半截图标（2026-12-02 就这么坏过一轮）。
// 做法：页面整体放大到「2 ÷ 屏幕倍数」，窗口跟着放大，拍下来正好是 2 倍。
// 编译：swiftc -O ui/tools/shot.swift -o ui/tools/shot
let a = CommandLine.arguments
let src = URL(fileURLWithPath: a[1]); let out = URL(fileURLWithPath: a[2])
let w = a.count > 3 ? Double(a[3])! : 1280; let h = a.count > 4 ? Double(a[4])! : 720
let app = NSApplication.shared; app.setActivationPolicy(.prohibited)
let win = NSWindow(contentRect: CGRect(x: -6000, y: -6000, width: w, height: h), styleMask: [.borderless], backing: .buffered, defer: false)
let zoom = 2.0 / Double(win.backingScaleFactor)
win.setContentSize(NSSize(width: w * zoom, height: h * zoom))
let web = WKWebView(frame: CGRect(x: 0, y: 0, width: w * zoom, height: h * zoom))
web.pageZoom = CGFloat(zoom)
class Nav: NSObject, WKNavigationDelegate {
    func webView(_ v: WKWebView, didFinish n: WKNavigation!) {
        // 等一秒：字体和图片要现读，刚说「加载完」时不一定都画上了
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.0) {
            let cfg = WKSnapshotConfiguration(); cfg.afterScreenUpdates = true
            v.takeSnapshot(with: cfg) { img, e in
                guard let img = img, let cg = img.cgImage(forProposedRect: nil, context: nil, hints: nil) else { print("fail \(String(describing: e))"); exit(1) }
                let rep = NSBitmapImageRep(cgImage: cg)
                guard let png = rep.representation(using: .png, properties: [:]) else { print("fail png"); exit(1) }
                try? png.write(to: out)
                print("ok \(cg.width)x\(cg.height)")
                exit(0)
            }
        }
    }
}
win.contentView = web; let nav = Nav(); web.navigationDelegate = nav
web.loadFileURL(src, allowingReadAccessTo: src.deletingLastPathComponent())
DispatchQueue.main.asyncAfter(deadline: .now() + 40) { print("timeout"); exit(2) }
app.run()

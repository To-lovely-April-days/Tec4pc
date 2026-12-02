import Cocoa
import WebKit
// 用法：pdf <html 路径> <输出 pdf 路径>
// 把一个网页按 A4 纸分页存成 PDF（字是字、能搜能选，不是一页一张图）。ui/tutorial/manual.py 用它出手册。
// 走的是系统的打印：不弹打印框，直接「存成 PDF」。页边距在网页自己的 CSS（@page）里定，这儿给 0。
// 编译：swiftc -O ui/tutorial/pdf.swift -o ui/tutorial/pdf
let a = CommandLine.arguments
let src = URL(fileURLWithPath: a[1]); let out = URL(fileURLWithPath: a[2])
let app = NSApplication.shared; app.setActivationPolicy(.prohibited)
let paper = NSSize(width: 595.28, height: 841.89)        // A4，单位是点（1/72 英寸）
let web = WKWebView(frame: CGRect(origin: .zero, size: paper))
let win = NSWindow(contentRect: CGRect(x: -6000, y: -6000, width: paper.width, height: paper.height), styleMask: [.borderless], backing: .buffered, defer: false)
win.contentView = web
class Nav: NSObject, WKNavigationDelegate {
    func webView(_ v: WKWebView, didFinish n: WKNavigation!) {
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.0) {
            let info = NSPrintInfo()
            info.paperSize = paper; info.topMargin = 0; info.bottomMargin = 0; info.leftMargin = 0; info.rightMargin = 0
            info.horizontalPagination = .fit; info.verticalPagination = .automatic
            info.jobDisposition = .save
            info.dictionary()[NSPrintInfo.AttributeKey.jobSavingURL] = out
            let op = v.printOperation(with: info)
            op.showsPrintPanel = false; op.showsProgressPanel = false
            op.view?.frame = CGRect(origin: .zero, size: paper)
            op.runModal(for: win, delegate: Done.shared, didRun: #selector(Done.ran(_:success:contextInfo:)), contextInfo: nil)
        }
    }
}
class Done: NSObject {
    static let shared = Done()
    @objc func ran(_ op: NSPrintOperation, success: Bool, contextInfo: UnsafeMutableRawPointer?) { print(success ? "ok" : "没存成"); exit(success ? 0 : 1) }
}
let nav = Nav(); web.navigationDelegate = nav
web.loadFileURL(src, allowingReadAccessTo: src.deletingLastPathComponent())
DispatchQueue.main.asyncAfter(deadline: .now() + 60) { print("超时"); exit(2) }
app.run()

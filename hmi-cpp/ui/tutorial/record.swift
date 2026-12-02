import Cocoa
import WebKit
import AVFoundation
// 用法：record <教程网页> <输出 mp4> <旁白 1.m4a> <旁白 2.m4a> …（每一步一个，按顺序；要 AAC 的，见 video.py）
// 把教程网页录成带旁白的视频：
//   1. 在离屏的 WebKit 里用「录视频模式」（地址带 #rec）打开教程，告诉它每一步的旁白有多长；
//   2. 它开始演，这边一张一张地拍，按网页自己的钟点把每张记进视频（拍得快慢不匀没关系，时间是准的）；
//   3. 演完以后，照网页记下的「每一步是几分几秒开始的」把旁白一段段放上去，导出 mp4。
// 全用系统自带的东西（WebKit、AVFoundation），不用另外装 ffmpeg。
// 编译：swiftc -O ui/tutorial/record.swift -o ui/tutorial/record
let a = CommandLine.arguments
guard a.count >= 4 else { print("用法：record <html> <out.mp4> <步骤旁白.aiff>…"); exit(64) }
let src = URL(fileURLWithPath: a[1]); let out = URL(fileURLWithPath: a[2])
let voices = a[3...].map { URL(fileURLWithPath: $0) }
let W = 1920, H = 1080
let durs: [Double] = voices.map { CMTimeGetSeconds(AVURLAsset(url: $0).duration) * 1000 }

let app = NSApplication.shared; app.setActivationPolicy(.prohibited)
// 窗口要真的在屏幕范围里，WebKit 才当页面是「显示着」的——不然过渡和动画一帧都不走
//（第二次录出来：标注、手指、弹出的键盘、登录后的总览页全没有，就是因为窗口摆在屏幕外面）。
// 又不想挡着人干活：把它压到桌面壁纸底下那一层，人看不见，也点不到
let win = NSWindow(contentRect: CGRect(x: 0, y: 0, width: 400, height: 300), styleMask: [.borderless], backing: .buffered, defer: false)
win.level = NSWindow.Level(rawValue: Int(CGWindowLevelForKey(.desktopWindow)) - 1)
win.ignoresMouseEvents = true
// 页面按 2 倍画（3840×2160 个点），记进视频时再缩回 1920×1080。
// 为什么不直接按 1 倍画：1 倍时浏览器把每个字的宽度取成整数个点，一行字比设计稿宽出一截，
// 顶栏那种排满的地方就挤了（录出来「总览」两个字竖着排、时钟被切掉一位）。2 倍画字宽是准的，缩下来边缘也更干净
let scale = Double(win.backingScaleFactor) / 2
let conf = WKWebViewConfiguration()
// 窗口不在屏幕上，WebKit 当它是「藏着的页面」，会把定时器放慢到一秒一跳——
// 教程里手指点键盘靠的就是定时器，第一次录出来「输入账号」那一步拖了二十多秒。把这条省电的规矩关掉
conf.preferences.setValue(false, forKey: "hiddenPageDOMTimerThrottlingEnabled")
conf.preferences.setValue(false, forKey: "pageVisibilityBasedProcessSuppressionEnabled")
let web = WKWebView(frame: CGRect(x: 0, y: 0, width: Double(W) / scale, height: Double(H) / scale), configuration: conf)
win.setContentSize(NSSize(width: Double(W) / scale, height: Double(H) / scale))
web.pageZoom = CGFloat(1.0 / scale)
win.contentView = web
// 被别的窗口整个盖住时 WebKit 也会当它藏起来了：把「看有没有被盖住」这件事关掉
let noOcclusion = Selector(("_setWindowOcclusionDetectionEnabled:"))
if web.responds(to: noOcclusion) { web.perform(noOcclusion, with: nil) }
win.orderFront(nil)

let tmp = out.deletingPathExtension().appendingPathExtension("silent.mov")
try? FileManager.default.removeItem(at: tmp); try? FileManager.default.removeItem(at: out)
let writer = try! AVAssetWriter(outputURL: tmp, fileType: .mov)
let vin = AVAssetWriterInput(mediaType: .video, outputSettings: [AVVideoCodecKey: AVVideoCodecType.h264, AVVideoWidthKey: W, AVVideoHeightKey: H,
    AVVideoCompressionPropertiesKey: [AVVideoAverageBitRateKey: 1_800_000, AVVideoMaxKeyFrameIntervalKey: 90]])      // 界面画面大半时间不动，这个码率够清楚，一分半钟的片子二十兆上下，微信发得出去
vin.expectsMediaDataInRealTime = true
let adaptor = AVAssetWriterInputPixelBufferAdaptor(assetWriterInput: vin, sourcePixelBufferAttributes: [
    kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA, kCVPixelBufferWidthKey as String: W, kCVPixelBufferHeightKey as String: H])
writer.add(vin)

var frames = 0, lastT = -1.0, marks: [Double] = []

func finish() {
    vin.markAsFinished()
    writer.finishWriting {
        // 把旁白一段段放到各自那一步开始的地方（晚 0.3 秒开口：画面先换过来再说话）
        let comp = AVMutableComposition()
        let video = AVURLAsset(url: tmp)
        let vt = comp.addMutableTrack(withMediaType: .video, preferredTrackID: kCMPersistentTrackID_Invalid)!
        try! vt.insertTimeRange(CMTimeRange(start: .zero, duration: video.duration), of: video.tracks(withMediaType: .video)[0], at: .zero)
        let at = comp.addMutableTrack(withMediaType: .audio, preferredTrackID: kCMPersistentTrackID_Invalid)!
        for (i, u) in voices.enumerated() where i < marks.count {
            let v = AVURLAsset(url: u)
            guard let tr = v.tracks(withMediaType: .audio).first else { continue }
            try? at.insertTimeRange(CMTimeRange(start: .zero, duration: v.duration), of: tr, at: CMTime(seconds: marks[i] / 1000 + 0.3, preferredTimescale: 600))
        }
        let ex = AVAssetExportSession(asset: comp, presetName: AVAssetExportPresetPassthrough)!        // 画面不再压一遍，原样装进 mp4
        ex.outputURL = out; ex.outputFileType = .mp4
        ex.exportAsynchronously {
            try? FileManager.default.removeItem(at: tmp)
            // 装进去的声音不是 AAC 就说出来：那种文件看着有音轨，播出来没声
            let snd = AVURLAsset(url: out).tracks(withMediaType: .audio).first?.formatDescriptions.first.map { CMFormatDescriptionGetMediaSubType($0 as! CMFormatDescription) }
            if snd != kAudioFormatMPEG4AAC { print("声音不是 AAC，多数播放器放不出声：旁白请用 m4a（AAC）"); exit(1) }
            print(ex.status == .completed ? "ok \(frames) 帧 \(String(format: "%.1f", lastT / 1000)) 秒 \(marks.count) 段旁白，各步开始于 \(marks.map { String(format: "%.1f", $0 / 1000) }.joined(separator: " ")) 秒" : "导出没成：\(String(describing: ex.error))")
            exit(ex.status == .completed ? 0 : 1)
        }
    }
}

func shoot() {
    // 先问网页现在几点、演到哪了，再拍一张：这张就记在它说的那个钟点上
    web.evaluateJavaScript("JSON.stringify([performance.now() - __t0, __marks, __done])") { r, _ in
        guard let s = r as? String, let d = s.data(using: .utf8), let j = try? JSONSerialization.jsonObject(with: d) as? [Any],
              let t = j[0] as? Double, let m = j[1] as? [Double], let done = j[2] as? Bool else { DispatchQueue.main.asyncAfter(deadline: .now() + 0.05) { shoot() }; return }
        marks = m
        let cfg = WKSnapshotConfiguration(); cfg.afterScreenUpdates = false
        web.takeSnapshot(with: cfg) { img, _ in
            // 一秒最多记 30 张：拍得比这快的那些不要（不然一分半钟八千多张，文件白白大一倍）
            if let cg = img?.cgImage(forProposedRect: nil, context: nil, hints: nil), t - lastT >= 33, vin.isReadyForMoreMediaData, let pool = adaptor.pixelBufferPool {
                var pb: CVPixelBuffer?
                CVPixelBufferPoolCreatePixelBuffer(nil, pool, &pb)
                if let pb = pb {
                    CVPixelBufferLockBaseAddress(pb, [])
                    if let ctx = CGContext(data: CVPixelBufferGetBaseAddress(pb), width: W, height: H, bitsPerComponent: 8, bytesPerRow: CVPixelBufferGetBytesPerRow(pb),
                                           space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue) {
                        ctx.interpolationQuality = .high
                        ctx.draw(cg, in: CGRect(x: 0, y: 0, width: W, height: H))
                    }
                    CVPixelBufferUnlockBaseAddress(pb, [])
                    if adaptor.append(pb, withPresentationTime: CMTime(seconds: t / 1000, preferredTimescale: 600)) { frames += 1; lastT = t }
                }
            }
            if done { finish() } else { DispatchQueue.main.async { shoot() } }
        }
    }
}

class Nav: NSObject, WKNavigationDelegate {
    func webView(_ v: WKWebView, didFinish n: WKNavigation!) {
        // 等一秒：图片和字要现读，刚说「加载完」时不一定都画上了
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.2) {
            writer.startWriting(); writer.startSession(atSourceTime: .zero)
            let list = durs.map { String(Int($0)) }.joined(separator: ",")
            v.evaluateJavaScript("recStart([\(list)])") { r, e in
                guard let n = r as? Int else { print("这个网页不是教程，或者不是新生成的（没有录视频模式）：\(String(describing: e))"); exit(1) }
                if n != durs.count { print("旁白 \(durs.count) 段，教程有 \(n) 步，对不上"); exit(1) }
                shoot()
            }
        }
    }
}
let nav = Nav(); web.navigationDelegate = nav
var comps = URLComponents(url: src, resolvingAgainstBaseURL: false)!; comps.fragment = "rec"
web.loadFileURL(comps.url!, allowingReadAccessTo: src.deletingLastPathComponent())
DispatchQueue.main.asyncAfter(deadline: .now() + 600) { print("超时"); exit(2) }
app.run()

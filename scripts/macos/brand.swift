// Maintainer-only rasterization of the approved vectors with macOS system frameworks.
import AppKit
import WebKit

let view = WKWebView()
let output = URL(fileURLWithPath: CommandLine.arguments[1])
let sizes = ["hero": [1200], "mark": [256], "wordmark": [828], "icon": [16,32,48,64,128,256,512,1024]]
for (name, widths) in sizes {
    let source = try String(contentsOfFile: "docs/brand/\(name).svg", encoding: .utf8)
    for width in widths {
        let height = name == "hero" ? 262 : name == "wordmark" ? 200 : width
        let svg = source.replacingOccurrences(of: "<svg ", with: "<svg width=\"\(width)\" height=\"\(height)\" ")
        let data = Data(svg.utf8).base64EncodedString()
        var waiting = true
        view.callAsyncJavaScript("""
            const img = new Image();
            img.src = 'data:image/svg+xml;base64,' + data;
            await img.decode();
            const c = document.createElement('canvas');
            c.width = img.width;
            c.height = img.height;
            c.getContext('2d').drawImage(img,0,0);
            return c.toDataURL('image/png').split(',')[1];
            """, arguments: ["data": data], in: nil, in: .page) { result in
            let bytes = try! result.get() as! String
            let file = name == "icon" && width != 1024 ? "icon-\(width)" : name
            try! Data(base64Encoded: bytes)!.write(to: output.appendingPathComponent(file+".png"))
            waiting = false
        }
        while waiting { RunLoop.current.run(until: Date(timeIntervalSinceNow: 0.01)) }
    }
}

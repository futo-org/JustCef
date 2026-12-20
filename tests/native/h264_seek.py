import argparse
import json
from pathlib import Path
import shutil
import tempfile
import threading

from run import Ctl, PageServer, W, OK, cdp, check, devtools_eval, shutdown


def verify(clip, control):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        shutil.copyfile(clip, root / "seek.mp4")
        (root / "index.html").write_text("<!doctype html><video muted></video>")
        server = PageServer(directory)
        args = ["--disable-accelerated-video-decode", "--enable-automation"]
        if control:
            args.append("--disable-features=MediaSourceSeiRecoveryPointKeyframe")
        ctl = Ctl(args)
        try:
            ctl.wait_note("Ready")
            window = ctl.create(server.origin + "/index.html", bridge=False)
            ctl.wait_note("LoadingState", lambda r: r.i32() == window and not r.b1())
            command = cdp(ctl, window, "Browser.getBrowserCommandLine")["arguments"]
            disabled = any(arg.startswith("--disable-features=") and
                           "MediaSourceSeiRecoveryPointKeyframe" in arg for arg in command)
            check(disabled == control, "Unexpected SEI recovery feature override")
            properties = {}
            decoder_ready = threading.Event()

            def observe(reader):
                if reader.i32() == window and reader.s() == "Media.playerPropertiesChanged":
                    for item in json.loads(reader.by())["properties"]:
                        properties[item["name"]] = item["value"]
                    if "kVideoDecoderName" in properties:
                        decoder_ready.set()

            ctl.note_handlers[16] = observe
            status, _ = ctl.result(ctl.call(52, W().i32(window).s("Media.playerPropertiesChanged").b))
            check(status == OK, "Media event subscription failed")
            cdp(ctl, window, "Media.enable")
            print(devtools_eval(ctl, window, "navigator.userAgent"))
            result = devtools_eval(ctl, window, """(async () => {
                const data = await (await fetch('/seek.mp4')).arrayBuffer();
                const type = 'video/mp4; codecs="avc1.64002a"';
                if (!MediaSource.isTypeSupported(type)) return 'H.264 unavailable';
                const frames = [];
                for (const target of [0, 5.9, 6.327021, 5.9, 6.327021]) {
                    const video = document.querySelector('video');
                    const ms = new MediaSource();
                    const url = URL.createObjectURL(ms);
                    const start = performance.now();
                    const frame = await new Promise(resolve => {
                        const timer = setTimeout(() => resolve('timeout'), 5000);
                        video.onerror = () => resolve(video.error.message);
                        ms.onsourceopen = () => {
                            const buffer = ms.addSourceBuffer(type);
                            buffer.timestampOffset = -121.1;
                            buffer.onupdateend = () => ms.endOfStream();
                            if (target) video.currentTime = target;
                            buffer.appendBuffer(data);
                            video.play().catch(error => resolve(error.message));
                        };
                        video.requestVideoFrameCallback((now, meta) => {
                            clearTimeout(timer);
                            resolve([meta.mediaTime, video.videoWidth, video.videoHeight, Math.round(now - start)]);
                        });
                        video.src = url;
                    });
                    video.pause();
                    video.removeAttribute('src');
                    video.load();
                    URL.revokeObjectURL(url);
                    frames.push(frame);
                    if (typeof frame === 'string') break;
                }
                return frames;
            })()""")
            decoder_ready.wait(4)
            print("Decoder", properties.get("kVideoDecoderName"), "frames [clip seconds, width, height, startup ms]", result)
            check(properties.get("kVideoDecoderName") == "FFmpegVideoDecoder", "Unexpected decoder")
            check(isinstance(result, list) and len(result) == 5 and all(
                isinstance(frame, list) and frame[1:3] == [1920, 1080] and abs(frame[0] - target) < 0.04
                for target, frame in zip([0, 5.9, 6.327021, 5.9, 6.327021], result)), "H.264 seek failed")
            shutdown(ctl)
        finally:
            ctl.close()
            server.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Check the local 1080p60 H.264 capture starting at 121.1 seconds with JUSTCEF_NATIVE.")
    parser.add_argument("clip", type=Path)
    parser.add_argument("--control", action="store_true", help="Run with Grayjay's SEI workaround enabled")
    options = parser.parse_args()
    verify(options.clip, options.control)

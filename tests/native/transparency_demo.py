import argparse
import os
from pathlib import Path

import jcipc
from jcipc import Ctl, PageServer, CN


def main():
    parser = argparse.ArgumentParser(description="Inspect native transparency and click-through in a Views window.")
    parser.add_argument('--native', default=os.environ.get('JUSTCEF_NATIVE', ''), help='Path to the patched native executable')
    parser.add_argument('--backend', choices=['x11', 'wayland'], help='Linux windowing backend')
    parser.add_argument('--opaque', action='store_true', help='Create an ordinary opaque window as a comparison')
    parser.add_argument('--click-through', choices=['off', 'window', 'content'], default='off',
                        help='Click-through mode for the window (default: off)')
    args = parser.parse_args()
    if not args.native or not Path(args.native).is_file():
        parser.error('Set JUSTCEF_NATIVE or --native to the rebuilt executable.')
    jcipc.NATIVE = str(Path(args.native).resolve())
    server = PageServer(str(Path(__file__).resolve().parent.parent / 'pages'))
    ctl = None
    try:
        extra = ['--enable-logging=stderr']
        if args.backend:
            extra.append('--ozone-platform=' + args.backend)
        ctl = Ctl(extra=extra)
        ctl.wait_note('Ready')
        window = ctl.create(server.origin + '/transparent-window.html', bridge=False,
                            frameless=True, transparent=not args.opaque)
        ctl.wait_note('LoadingState', lambda r: r.i32() == window and not r.b1())
        mode = ['off', 'window', 'content'].index(args.click_through)
        if mode:
            status, payload = ctl.result(ctl.call(jcipc.C['SetClickThrough'], jcipc.W().i32(window).u8(mode).b))
            print('Click-through %s: status %d' % (args.click_through, status))
        print('Opened ' + ('opaque control' if args.opaque else 'transparent native') + ' window.')
        print('Native log:', ctl.log_path)
        input('Inspect transparency, resize/restore and page controls. Press Enter here to close. ')
    except KeyboardInterrupt:
        pass
    finally:
        if ctl is not None:
            if not ctl.closed.is_set():
                ctl.notify(CN['Exit'])
                ctl.closed.wait(10)
            ctl.close()
        server.close()


if __name__ == '__main__':
    main()

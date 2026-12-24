#!/usr/bin/env python3
"""Exercise only argument parsing and config_uac against temporary ordinary files. No USB access."""
import os
from pathlib import Path
import subprocess
import tempfile
import shutil

SOURCE = Path(__file__).resolve().parents[1] / "resources/sv_hal_uvc_configfs.sh"

def main():
    text = SOURCE.read_text()
    prefix = text.split("\nUSB_DEVICE_DIR=", 1)[0]
    function = text[text.index("config_uac()") : text.index("###########################################HID")]
    with tempfile.TemporaryDirectory(prefix="hal-uac-config-") as folder:
        root = Path(folder)
        probe = root / "arguments.sh"
        probe.write_text(prefix + '\nprintf "%s\\n" "$*"\n')
        for mode, expected in [("uvc", "-a1 -d0"), ("uvc-uac", "-a1 -d1"), ("uac", "-a0 -d1")]:
            result = subprocess.run(["sh", str(probe), mode], text=True, capture_output=True)
            assert result.returncode == 0 and result.stdout.startswith(expected), result
        result = subprocess.run(["sh", str(probe)], text=True, capture_output=True)
        assert result.returncode == 0 and result.stdout.startswith("-a1 -d0")
        assert subprocess.run(["sh", str(probe), "invalid"], capture_output=True).returncode == 2
        for channels, mask in [("1", "0x01"), ("2", "0x03")]:
            functions = root / ("functions" + channels)
            functions.mkdir()
            config = root / "configure.sh"
            config.write_text(function + '\nUSB_FUNCTIONS_DIR=$1\nUAC_CHANNEL_MASK=$2\nconfig_uac\n')
            result = subprocess.run(["sh", str(config), str(functions), mask], capture_output=True)
            assert result.returncode == 0
            attributes = functions / "uac1.instance0"
            for name, value in [("p_chmask", mask), ("p_srate", "16000"), ("c_srate", "16000"), ("p_ssize", "0x02"), ("c_chmask", "0x00"), ("req_number", "0x02")]:
                assert (attributes / name).read_text().strip() == value
        env = dict(os.environ, SV_HAL_UAC_CHANNELS="3")
        assert subprocess.run(["sh", str(probe), "uvc-uac"], env=env, capture_output=True).returncode == 2
    print("PASS: UVC default, UVC+UAC/UAC modes, invalid options, PCM descriptor attributes (temporary files only)")

def test_full_script():
    source = SOURCE.read_text()
    shell = ["busybox", "sh"] if shutil.which("busybox") else ["sh"]
    with tempfile.TemporaryDirectory(prefix='hal-usb-review-') as folder:
        for mode in ['success', 'fail_uvc_create', 'fail_uvc_attribute', 'fail_uvc_link', 'fail_uac_link', 'no_udc', 'multiple_udc', 'fail_mount', 'fail_cleanup', 'bad_rate', 'bad_udc_readback']:
            root=Path(folder)/mode; root.mkdir()
            for d in ['sys/kernel/config/usb_gadget','sys/class/udc/1f284200.mock-udc']:(root/d).mkdir(parents=True,exist_ok=True)
            if mode=='no_udc': (root/'sys/class/udc/1f284200.mock-udc').rmdir()
            if mode=='multiple_udc': (root/'sys/class/udc/second-controller').mkdir()
            if mode=='fail_mount': (root/'sys/kernel/config/usb_gadget').rmdir()
            if mode=='fail_cleanup':
                (root/'sys/kernel/config/usb_gadget/s-star').mkdir()
                (root/'sys/kernel/config/usb_gadget/s-star/UDC').write_text('')
            text=source
            for absolute in ['/sys/','/dev/','/customer/']:text=text.replace(absolute,str(root)+absolute)
            mock='''
mount() { return 0; }
umount() { return 0; }
fuser() { return 1; }
mkdir() {
    command mkdir -p "$@" || return 1
    if [ "$1" = "$USB_DEVICE_DIR" ]; then command mkdir -p "$USB_FUNCTIONS_DIR"; fi
    if [ "$1" = "$USB_FUNCTIONS_DIR/uvc.instance0" ]; then
        for dir in control/processing/default control/terminal/camera/default control/class/fs control/class/ss streaming/class/fs streaming/class/hs streaming/class/ss; do
            command mkdir -p "$1/$dir" || return 1
        done
        : > "$1/control/terminal/camera/default/bmControls"
        : > "$1/control/processing/default/bmControls"
    fi
    return 0
}
            '''
            if mode=='fail_uvc_link':mock+='\nln() { if [ "$2" = "$USB_FUNCTIONS_DIR/uvc.instance0" ] && [ "$3" = "$USB_CONFIGS_DIR/uvc.instance0" ]; then echo "injected UVC link failure" >&2; return 1; fi; command ln "$@"; }\n'
            failures = {
                'fail_uvc_create': 'mkdir() { if [ "$1" = "$USB_FUNCTIONS_DIR/uvc.instance0" ]; then return 1; fi; command mkdir -p "$@"; }',
                'fail_uvc_attribute': 'mkdir() { command mkdir -p "$@"; if [ "$1" = "$USB_DEVICE_DIR" ]; then command mkdir -p "$USB_FUNCTIONS_DIR/uvc.instance0/streaming_maxpacket"; fi; }',
                'fail_uac_link': 'ln() { if [ "$3" = "$USB_CONFIGS_DIR/uac1.instance0" ]; then return 1; fi; command ln "$@"; }',
                'fail_mount': 'mount() { return 1; }',
                'fail_cleanup': 'rmdir() { return 1; }',
                'bad_rate': 'cat() { case "$1" in */p_srate) echo 48000 ;; *) command cat "$@" ;; esac; }',
                'bad_udc_readback': 'cat() { case "$1" in */UDC) echo wrong-controller ;; *) command cat "$@" ;; esac; }',
            }
            mock += failures.get(mode, '') + '\n'
            assert text.endswith('main "$@"\n')
            text=text[:-len('main "$@"\n')]+mock+'\nmain "$@"\n'
            probe=root/'probe.sh';probe.write_text(text)
            result=subprocess.run(shell + [str(probe),'uvc-uac'],capture_output=True,text=True,timeout=10,env=dict(os.environ,SV_HAL_UAC_CHANNELS='2'))
            gadget=root/'sys/kernel/config/usb_gadget/s-star';config=gadget/'configs/default.1'
            attrs=gadget/'functions/uac1.instance0'
            if mode=='success':
                assert result.returncode==0 and not result.stderr,result.stderr
                assert (config/'uvc.instance0').exists() and (config/'uac1.instance0').exists()
                assert (attrs/'p_srate').read_text().strip()=='16000'
                assert (attrs/'p_chmask').read_text().strip()=='0x03' and (attrs/'c_chmask').read_text().strip()=='0x00'
            else:
                assert result.returncode != 0, (mode, result.stdout, result.stderr)
                assert 'UDC configuration is done' not in result.stdout, mode
                assert not (gadget/'UDC').exists() or not (gadget/'UDC').read_text().strip(), mode
        print('PASS: full-script success and ten injected failures; no hardware access')

def test_empty_format_cleanup():
    text = SOURCE.read_text()
    cleanup = text[text.index('config_clear()'):text.index('usage()')]
    formats = ['uncompressed/yuyv', 'uncompressed/nv12', 'mjpeg/default',
               'framebase/h264', 'framebase/h265', 'framebase/av1']
    with tempfile.TemporaryDirectory(prefix='hal-usb-cleanup-') as folder:
        root = Path(folder)
        gadget = root / 'gadget'
        for name in formats:
            (gadget / 'functions/uvc.instance0/streaming' / name).mkdir(parents=True)
        (gadget / 'configs/default.1/strings/0x409').mkdir(parents=True)
        (gadget / 'strings/0x409').mkdir(parents=True)
        (gadget / 'UDC').write_text('')
        # Emulate kernel-provided containers disappearing when configfs objects are removed.
        # Reject unmatched globs: the old direct rmdir .../*p would fail this test.
        mocks = r"""
echo() {
    # Model an unbound UDC rejecting another unbind before cleanup. Any empty
    # echo here would be the buggy unconditional unbind path.
    if [ "$#" -eq 1 ] && [ -z "$1" ]; then return 1; fi
    command echo "$@"
}
rmdir() {
    for directory in "$@"; do
        [ -d "$directory" ] || return 1
        command rm -r "$directory" || return 1
    done
}
"""
        script = root / 'cleanup.sh'
        script.write_text('set -e\n' + cleanup + mocks +
                          '\nUSB_DEVICE_DIR=$1\nUSB_CONFIGS_DIR=$1/configs/default.1\n'
                          'USB_FUNCTIONS_DIR=$1/functions\nFFS_NAME=bulk\nconfig_clear\n')
        result = subprocess.run(['sh', str(script), str(gadget)], capture_output=True, text=True)
        assert result.returncode == 0, result.stderr
        assert not gadget.exists()
    print('PASS: cleanup recovers six empty UVC format directories after interrupted preparation')

if __name__ == "__main__":
    main()
    test_full_script()
    test_empty_format_cleanup()

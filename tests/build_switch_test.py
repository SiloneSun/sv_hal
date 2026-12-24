#!/usr/bin/env python3
"""Validate SDK option dependencies and deployment control flow without a compiler.

Uses temporary placeholder sources, touch-only Make recipes and mock build tools.
Never invokes the SDK Makefile/toolchain or modifies real objects/deployment files.
"""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MAKE_FRAGMENT = ROOT.parent / "hal_demo2.mk"
BUILD_SCRIPT = ROOT.parents[2] / "hal_build.sh"


def test_option_dependencies():
    with tempfile.TemporaryDirectory(prefix="hal-switch-check-") as directory:
        root = Path(directory)
        app = root / "applications/hal_demo2/sv_hal"
        for name in (
            "app/main.cpp", "hal_adaptor/sigma/sigma_308_factory.cpp",
            "app/web/web_server.cpp", "app/uvc/uvc_protocol_adapter.cpp",
            "hal_adaptor/sigma/uvc/sigma_308_uvc.cpp", "bsp/308g/uvc/runtime.cpp",
            "bsp/308g/uvc/sdk/ss_uvc.c", "app/hid/hid_service.cpp",
            "third_party/cjson/cJSON.c", "hal_adaptor/sigma/audio/sigma_308_audio.cpp",
            "bsp/308g/audio/uac_runtime.cpp", "bsp/308g/audio/alsa_pcm.c",
            "bsp/308g/recording/av_recorder.cpp", "bsp/308g/recording/mp4_muxer.cpp",
        ):
            source = app / name
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_text("placeholder, never compiled\n")
        probe = root / "probe.mk"
        probe.write_text(
            f"BUILD_TOP := {root}\nMODULE_PATH := applications/hal_demo2\nARCH := arm\n"
            f"include {MAKE_FRAGMENT}\n"
            ".PHONY: probe\nprobe: $(HAL_DEMO2_BUILD_OBJECTS)\n"
            "$(patsubst %.cpp,%.user.arm.o,$(filter %.cpp,$(HAL_DEMO2_BUILD_SOURCES))): %.user.arm.o: %.cpp\n"
            "\t@printf '%s|%s\\n' '$@' '$<' >> trace\n\t@touch '$@'\n"
            "$(patsubst %.c,%.user.arm.o,$(filter %.c,$(HAL_DEMO2_BUILD_SOURCES))): %.user.arm.o: %.c\n"
            "\t@printf '%s|%s\\n' '$@' '$<' >> trace\n\t@touch '$@'\n"
        )

        def run(web, hid, uvc, default_goal=False, uac=0):
            trace = root / "trace"
            trace.unlink(missing_ok=True)
            command = ["make", "--no-print-directory", "-f", str(probe)]
            if not default_goal:
                command.append("probe")
            command += [f"SV_HAL_ENABLE_WEB={web}", f"SV_HAL_ENABLE_HID={hid}", f"SV_HAL_ENABLE_UVC={uvc}", f"SV_HAL_ENABLE_UAC={uac}"]
            result = subprocess.run(command, cwd=root, capture_output=True, text=True)
            assert result.returncode == 0, result.stdout + result.stderr
            rows = trace.read_text().splitlines() if trace.exists() else []
            for row in rows:
                _, source = row.split("|")
                assert source.endswith((".cpp", ".c")), row  # $< must remain the source, not the stamp.
            return [str(Path(row.split("|")[0]).relative_to(app)) for row in rows]

        first = run(0, 0, 1, default_goal=True)
        assert any("main." in x for x in first) and any("uvc_protocol_adapter" in x for x in first), first
        assert run(0, 0, 1) == [], "same options unexpectedly rebuilt objects"
        web = run(1, 0, 0)
        assert any("main." in x for x in web) and any("sigma_308_factory." in x for x in web), web
        assert any("web_server" in x for x in web) and not any("/uvc/" in x for x in web), web
        assert run(1, 0, 0) == [], "same Web-only options unexpectedly rebuilt objects"
        again = run(0, 0, 1)
        assert any("main." in x for x in again) and any("uvc_protocol_adapter" in x for x in again), again
        # 模拟旧-MM .d仍引用本轮删除的两个头：不调用编译器，只观察重建/刷新机会。
        retired = [app / "app/camera/camera.h", app / "app/uvc/uvc_service.h"]
        stale = root / "stale.d"
        main_object = app / "app/main.user.arm.o"
        stale.write_text(str(main_object) + ": " + " ".join(map(str, retired)) + "\n")
        probe.write_text(probe.read_text() + "\n-include " + str(stale) + "\n")
        rebuilt = run(0, 0, 1)
        assert any("main." in x for x in rebuilt), rebuilt
        assert not any(path.exists() for path in retired), "retired header rule recreated old API files"
        stale.unlink()
        assert run(0, 0, 1) == [], "refreshed dependency fixture should remain incremental"
        hid = run(0, 1, 0)
        assert any("main." in x for x in hid) and any("hid_service" in x for x in hid), hid
        assert any("cJSON" in x for x in hid), hid
        audio = run(0, 0, 1, uac=1)
        assert any("main." in x for x in audio) and any("sigma_308_factory." in x for x in audio), audio
        assert any("uac_runtime" in x for x in audio) and any("alsa_pcm" in x for x in audio), audio
        assert any("av_recorder" in x for x in audio) and any("mp4_muxer" in x for x in audio), audio
        assert run(0, 0, 1, uac=1) == [], "unchanged UAC config must stay incremental"
        without_audio = run(0, 0, 1)
        assert any("main." in x for x in without_audio), without_audio
        assert not any("/audio/" in x for x in without_audio), without_audio


def test_build_script():
    with tempfile.TemporaryDirectory(prefix="hal-script-check-") as directory:
        root = Path(directory)
        script = root / "hal_build.sh"
        script.write_text(BUILD_SCRIPT.read_text())
        bin_dir = root / "mockbin"
        bin_dir.mkdir()

        def tool(name, body):
            path = bin_dir / name
            path.write_text("#!/bin/bash\nset -eu\n" + body)
            path.chmod(0o755)

        tool("make", '''printf 'make:%s\\n' "$*" >> "$HAL_TEST_TRACE"
[ "${HAL_TEST_FAIL_MAKE:-0}" = 0 ] || exit 37
mkdir -p ./out/arm/app
printf 'new mock binary\\n' > ./out/arm/app/prog_hal_demo2
''')
        tool("cp", 'printf "cp\\n" >> "$HAL_TEST_TRACE"\nexec /bin/cp "$@"\n')
        tool("mock-objcopy", '''printf 'objcopy\\n' >> "$HAL_TEST_TRACE"
[ "${HAL_TEST_FAIL_OBJCOPY:-0}" = 0 ] || exit 38
/bin/cp "$2" "$3"
''')
        tool("mock-strip", 'printf "strip\\n" >> "$HAL_TEST_TRACE"\n')
        tool("copy_file", 'printf "deploy:%s\\n" "$1" >> "$HAL_TEST_TRACE"\n/bin/cp "$1" "$2"\n')
        env = os.environ.copy()
        env.update(PATH=str(bin_dir) + ":" + env["PATH"], HAL_TOOLCHAIN_PREFIX=str(bin_dir / "mock-"),
                   HAL_DEPLOY_DIR=str(root / "deploy"), HAL_TEST_TRACE=str(root / "trace"),
                   SV_HAL_ENABLE_WEB="1", SV_HAL_ENABLE_HID="0", SV_HAL_ENABLE_UVC="0", SV_HAL_ENABLE_UAC="0")
        old = root / "out/arm/app/prog_hal_demo2"
        old.parent.mkdir(parents=True)
        old.write_text("stale binary\n")

        def run():
            return subprocess.run(["bash", str(script)], cwd="/tmp", env=env, capture_output=True, text=True)

        trace_file = root / "trace"
        env["HAL_TEST_FAIL_MAKE"] = "1"
        result = run()
        assert result.returncode == 37, result.stderr
        trace = trace_file.read_text()
        assert trace.startswith("make:") and trace.count("\n") == 1, trace
        assert not (root / "deploy").exists(), "failed build deployed stale output"
        del env["HAL_TEST_FAIL_MAKE"]
        trace_file.unlink()
        result = run()
        assert result.returncode == 0, result.stderr
        for name in ("prog_hal_demo2.origin", "prog_hal_demo2", "prog_hal_demo2.debug"):
            assert (root / "deploy" / name).read_text() == "new mock binary\n"
        trace = trace_file.read_text()
        assert "SV_HAL_ENABLE_WEB=1" in trace and "SV_HAL_ENABLE_UVC=0" in trace
        trace_file.unlink()
        env.update(SV_HAL_ENABLE_WEB="0", SV_HAL_ENABLE_UVC="1", SV_HAL_ENABLE_UAC="1")
        result = run()
        assert result.returncode == 0, result.stderr
        trace = trace_file.read_text()
        assert "SV_HAL_ENABLE_WEB=0" in trace and "SV_HAL_ENABLE_UVC=1" in trace and "SV_HAL_ENABLE_UAC=1" in trace
        trace_file.unlink()
        env["HAL_TEST_FAIL_OBJCOPY"] = "1"
        result = run()
        assert result.returncode == 38, result.stderr
        trace = trace_file.read_text()
        assert "strip\n" not in trace and "deploy:" not in trace, trace


if __name__ == "__main__":
    test_option_dependencies()
    print("PASS: option switching including UAC, unchanged incremental build, retired header dependencies, default goal and $< source dependency")
    test_build_script()
    print("PASS: build/deployment failure handling and option overrides")
    print("No compiler or actual SDK build/deployment was invoked.")

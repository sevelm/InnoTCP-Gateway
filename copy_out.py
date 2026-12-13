from pathlib import Path

from SCons.Script import Copy

Import("env")

project_dir = Path(env.subst("$PROJECT_DIR"))
build_dir = project_dir / "build"
firmware_dir = build_dir
if env["INNOTCP_LOCAL_WIFI"]:
    # This firmware may contain credentials. Never replace a public image with it.
    firmware_dir = build_dir / "local"
    print("Local WiFi configuration detected. Firmware output goes to build/local/.")


def export_image(destination, source, *targets):
    image = env.Command(str(destination), source, Copy("$TARGET", "$SOURCE"))
    for target in targets:
        env.Alias(target, image)


export_image(
    firmware_dir / env.subst("${PROGNAME}.bin"),
    "$BUILD_DIR/${PROGNAME}.bin",
    "buildprog",
    "upload",
)
export_image(
    build_dir / f"UI_InnoTCPGateway_Fw_{env['INNOTCP_UI_VERSION']}.bin",
    "$BUILD_DIR/spiffs.bin",
    "buildfs",
    "uploadfs",
)

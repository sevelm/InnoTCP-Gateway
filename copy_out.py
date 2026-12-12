from pathlib import Path

from SCons.Script import Copy

Import("env")

build_dir = Path(env.subst("$PROJECT_DIR")) / "build"


def export_image(filename, source, *targets):
    image = env.Command(str(build_dir / filename), source, Copy("$TARGET", "$SOURCE"))
    for target in targets:
        env.Alias(target, image)


export_image(
    env.subst("${PROGNAME}.bin"),
    "$BUILD_DIR/${PROGNAME}.bin",
    "buildprog",
    "upload",
)
export_image(
    f"UI_InnoTCPGateway_Fw_{env['INNOTCP_UI_VERSION']}.bin",
    "$BUILD_DIR/spiffs.bin",
    "buildfs",
    "uploadfs",
)

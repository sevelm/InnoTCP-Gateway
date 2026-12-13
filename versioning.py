import re
from pathlib import Path

Import("env")

project_dir = Path(env.subst("$PROJECT_DIR"))


def read_version(filename):
    version = (project_dir / filename).read_text(encoding="utf-8").strip()
    if not re.fullmatch(r"V\.\d{4}\.\d{2}\.\d{2}-\d{3}", version):
        raise ValueError(f"{filename} muss eine Version im Format V.JJJJ.MM.TT-NNN enthalten.")
    return version


firmware_version = read_version("VersionMain.txt")
ui_version = read_version("VersionUi.txt")
env.Replace(PROGNAME=f"MAIN_InnoTCPGateway_Fw_{firmware_version}")
env.Append(CPPDEFINES=[("FW_VERSION_MAIN", f'\\"{firmware_version}\\"')])
env["INNOTCP_UI_VERSION"] = ui_version

# Changing between local and public builds must also invalidate cached objects.
env["INNOTCP_LOCAL_WIFI"] = (project_dir / "include" / "wifi_config.local.hpp").is_file()
if env["INNOTCP_LOCAL_WIFI"]:
    env.Append(CPPDEFINES=["INNOTCP_LOCAL_WIFI_CONFIG"])

# Keep local user and checkout paths out of __FILE__ in public images.
for directory, label in ((Path(env.subst("$PROJECT_PACKAGES_DIR")), "packages"),
                         (project_dir, "InnoTCP-Gateway")):
    for prefix in sorted({str(directory), directory.as_posix()}):
        env.Append(CCFLAGS=[f"-fmacro-prefix-map={prefix}={label}"])

ui_version_file = Path(env.subst("$PROJECT_DATA_DIR")) / "ui_version.txt"
ui_version_text = f"{ui_version}\n"
if not ui_version_file.is_file() or ui_version_file.read_text(encoding="utf-8") != ui_version_text:
    ui_version_file.write_text(ui_version_text, encoding="utf-8")

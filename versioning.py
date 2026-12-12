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

ui_version_file = Path(env.subst("$PROJECT_DATA_DIR")) / "ui_version.txt"
ui_version_text = f"{ui_version}\n"
if not ui_version_file.is_file() or ui_version_file.read_text(encoding="utf-8") != ui_version_text:
    ui_version_file.write_text(ui_version_text, encoding="utf-8")

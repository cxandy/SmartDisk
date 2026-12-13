import os,subprocess
from pathlib import Path
def compile_run(source, binary):
    if os.name == "nt":
        vswhere=Path("C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe")
        installation=subprocess.check_output([str(vswhere),"-latest","-products","*","-property","installationPath"],text=True).strip()
        setup=Path(installation)/"VC/Auxiliary/Build/vcvars64.bat"
        command=subprocess.list2cmdline(["cl","/nologo","/std:c11","/utf-8","/D_CRT_SECURE_NO_WARNINGS",str(source),"/Fe:"+str(binary),"/Fo:"+str(binary.with_suffix(".obj"))])
        batch=binary.with_suffix(".cmd")
        batch.write_text('@echo off\ncall "'+str(setup)+'" >nul\nif errorlevel 1 exit /b\n'+command+'\n')
        subprocess.run(["cmd","/d","/c",str(batch)],cwd=binary.parent,check=True)
    else:
        subprocess.run(["gcc","-std=c11","-Wall","-Wextra","-Werror","-g","-fsanitize=address,undefined","-fno-omit-frame-pointer","-no-pie",str(source),"-o",str(binary)],check=True)
    subprocess.run([str(binary)],cwd=binary.parent,check=True)

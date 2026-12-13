"""Render production LVGL on Windows/MSVC or POSIX/GCC.
Set READER_RENDER_ASAN=1 for AddressSanitizer (a separate build directory).
"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
build = Path(tempfile.gettempdir()) / 'tfreader-dashboard-host'
build.mkdir(exist_ok=True)
root = ROOT.as_posix()
asan = os.environ.get('READER_RENDER_ASAN') == '1'
if asan:
    flags = '''if(MSVC)
 target_compile_options(dashboard PRIVATE /fsanitize=address)
else()
 target_compile_options(dashboard PRIVATE -fsanitize=address -g)
 target_link_options(dashboard PRIVATE -fsanitize=address)
endif()'''
else:
    flags = ''
(build / 'CMakeLists.txt').write_text(f'''cmake_minimum_required(VERSION 3.16)
project(dashboard C)
file(GLOB_RECURSE sources "{root}/components/lvgl/src/*.c")
add_executable(dashboard ${{sources}} "{root}/main/dashboard.c" "{root}/main/ui_font.c" "{root}/tests/dashboard_render.c")
target_include_directories(dashboard PRIVATE "{root}/components/lvgl" "{root}/main" "{root}/tests/stubs")
target_compile_definitions(dashboard PRIVATE LV_CONF_INCLUDE_SIMPLE=1)
if(MSVC)
 target_compile_options(dashboard PRIVATE /utf-8 /std:c11 /Zi)
 target_link_options(dashboard PRIVATE /DEBUG /INCREMENTAL:NO)
 target_compile_definitions(dashboard PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
 target_link_libraries(dashboard m)
endif()
{flags}
''')
output = ROOT / 'docs/screenshots/dashboard'
output.mkdir(parents=True, exist_ok=True)
out = build / (('out-win' if os.name == 'nt' else 'out') + ('-asan' if asan else ''))
env = os.environ.copy()
if os.name == 'nt':
    vswhere = 'C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe'
    vs = Path(subprocess.check_output([vswhere, '-latest', '-products', '*',
                                      '-property', 'installationPath'], text=True).strip())
    cmake = shutil.which('cmake') or 'C:/Espressif/tools/cmake/3.30.2/bin/cmake.exe'
    ninja = shutil.which('ninja')
    if not ninja:
        raise RuntimeError('Ninja must be on PATH')
    commands = [
        ['call', str(vs / 'VC/Auxiliary/Build/vcvars64.bat')],
        [cmake, '-S', str(build), '-B', str(out), '-G', 'Ninja', '-DCMAKE_MAKE_PROGRAM=' + ninja],
        [cmake, '--build', str(out), '-j', '8'],
    ]
    batch = build / 'build.cmd'
    batch.write_text('@echo off\n' + '\nif errorlevel 1 exit /b\n'.join(
        subprocess.list2cmdline(c) for c in commands) + '\n')
    subprocess.run(['cmd', '/d', '/c', str(batch)], check=True)
    binary = out / 'dashboard.exe'
    if asan:
        runtime = sorted(vs.glob('VC/Tools/MSVC/*/bin/Hostx64/x64/clang_rt.asan_dynamic-x86_64.dll'))[-1]
        env['PATH'] = str(runtime.parent) + os.pathsep + env.get('PATH', '')
else:
    subprocess.run(['cmake', '-S', str(build), '-B', str(out), '-G', 'Ninja'], check=True)
    subprocess.run(['cmake', '--build', str(out), '-j', '8'], check=True)
    binary = out / 'dashboard'
subprocess.run([str(binary)], cwd=output, env=env, check=True)

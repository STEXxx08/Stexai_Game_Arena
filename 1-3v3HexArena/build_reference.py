"""从源码构建默认工作区的裁判和官方陪练。"""
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
WORKSPACE = ROOT / 'workspace'
sys.path.insert(0, str(WORKSPACE))
import build  # noqa: E402
import match  # noqa: E402


def main():
    if os.name != 'nt':
        raise SystemExit('裁判 arena.cpp 直接调用 Windows API，目前仅支持 Windows。')
    compiler = build.find_compiler()
    if not compiler:
        raise SystemExit('没有找到 g++；请设置 CXX 或把编译器加入 PATH。')

    (WORKSPACE / 'bots').mkdir(exist_ok=True)
    env = dict(os.environ)
    env['PATH'] = str(Path(compiler).resolve().parent) + os.pathsep + env.get('PATH', '')
    for name, out_exe in match.BUILTIN.items():
        src_path = ROOT / 'sparring' / f'{name}.cpp'
        subprocess.run(
            [compiler, '-std=c++17', '-O2', '-static', '-s', '-I', str(WORKSPACE),
             str(src_path), '-o', str(out_exe)],
            cwd=ROOT / 'sparring', env=env, check=True, timeout=300
        )
        print(f'{name:22s}: {out_exe}')
    print(f'arena: {match.arena_exe()}')


if __name__ == '__main__':
    main()

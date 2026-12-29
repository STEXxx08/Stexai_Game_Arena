"""从源码构建默认工作区的 S2 统一裁判和全部官方陪练。"""
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
WORKSPACE = ROOT / 'workspace'
RUNNER_DIR = ROOT / 'runner'
SPARRING_DIR = ROOT / 'sparring'
sys.path.insert(0, str(WORKSPACE))
import build  # noqa: E402


def _run(cmd, cwd, env):
    subprocess.run(cmd, cwd=cwd, env=env, check=True, timeout=300)


def main():
    if os.name != 'nt':
        raise SystemExit('裁判 runner/hexarena_runner.cpp 直接调用 Windows API，目前仅支持 Windows。')
    compiler = build.find_compiler()
    if not compiler:
        raise SystemExit('没有找到 g++；请设置 CXX 或把编译器加入 PATH。')

    env = dict(os.environ)
    env['PATH'] = str(Path(compiler).resolve().parent) + os.pathsep + env.get('PATH', '')

    # 1. 构建统一三模式裁判 workspace/arena.exe
    arena_out = WORKSPACE / 'arena.exe'
    _run(
        [
            compiler, '-std=c++17', '-O2', '-static', '-municode', '-pthread',
            '-I', str(WORKSPACE), '-I', str(RUNNER_DIR),
            str(RUNNER_DIR / 'hexarena_runner.cpp'), '-o', str(arena_out),
        ],
        cwd=ROOT,
        env=env,
    )
    print(f'{"arena":28s}: {arena_out}')

    # 2. 构建 S2 攻防与皇冠官方陪练（各 8 个）
    bots_root = WORKSPACE / 'bots'
    for mode in ('crown', 'payload'):
        out_dir = bots_root / mode
        out_dir.mkdir(parents=True, exist_ok=True)
        for src in sorted((SPARRING_DIR / mode).glob('*.cpp')):
            out_exe = out_dir / f'{src.stem}.exe'
            _run(
                [
                    compiler, '-std=c++17', '-O2', '-static', '-s',
                    '-I', str(WORKSPACE),
                    str(src), '-o', str(out_exe),
                ],
                cwd=SPARRING_DIR / mode,
                env=env,
            )
            print(f'{mode + "/" + src.stem:28s}: {out_exe}')

    # 3. 构建三模式通用基准陪练 workspace/bots/v3_baseline.exe
    v3_src = SPARRING_DIR / 'v3_baseline.cpp'
    if v3_src.is_file():
        v3_out = bots_root / 'v3_baseline.exe'
        _run(
            [
                compiler, '-std=c++17', '-O2', '-static', '-s',
                '-I', str(WORKSPACE),
                str(v3_src), '-o', str(v3_out),
            ],
            cwd=SPARRING_DIR,
            env=env,
        )
        print(f'{"v3_baseline":28s}: {v3_out}')


if __name__ == '__main__':
    main()

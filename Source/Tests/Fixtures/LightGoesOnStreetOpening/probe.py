"""用官方合同测试目标验证原始开场按钮，支持独立构建目录。"""
import argparse
from pathlib import Path
import subprocess

workspace = Path(__file__).resolve().parents[6]
parser = argparse.ArgumentParser()
parser.add_argument("--build-root", type=Path, default=workspace / "ForestEngine/.build")
parser.add_argument("--configuration", choices=("Debug", "Release"), default="Release")
args = parser.parse_args()
test = args.build_root / "cmake-win/ForestEngine" / args.configuration / "ForestContractTests.exe"
source = workspace / "LightGoesOnSliceDemoProject/Assets/UI/StartGame.xaml"
subprocess.run([test, "--ui-start-button", source], cwd=workspace, check=True)

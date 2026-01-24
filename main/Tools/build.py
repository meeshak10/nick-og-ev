#!/usr/bin/env python3
"""
Build and upload script for Science Olympiad EV

Usage:
    python build.py              # Compile only
    python build.py --upload     # Compile and upload
    python build.py --port COM3  # Specify port (auto-detects by default)
    python build.py --ports      # List available ports
    python build.py --clean      # Clean build (slower, use if you see linker errors)

Requirements:
    - arduino-cli installed and in PATH, or Arduino IDE 2.x installed
    - config.json in the same directory with board settings
"""

import argparse
from datetime import datetime
import json
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path

# ANSI color codes (work on Linux and Windows 10+ PowerShell/CMD)
class Colors:
    RESET = '\033[0m'
    BOLD = '\033[1m'
    RED = '\033[31m'
    GREEN = '\033[32m'
    YELLOW = '\033[33m'
    BLUE = '\033[34m'
    MAGENTA = '\033[35m'
    CYAN = '\033[36m'
    WHITE = '\033[37m'

# Global flag to disable colors (set by --no-color flag)
_color_enabled = None


def supports_color():
    """Check if the terminal supports ANSI color codes.
    
    Works on Linux/Mac and Windows 10+ PowerShell/CMD.
    Respects NO_COLOR environment variable and --no-color flag.
    """
    global _color_enabled
    
    # If explicitly disabled via flag, return False
    if _color_enabled is False:
        return False
    
    # Respect NO_COLOR convention (https://no-color.org/)
    if os.environ.get('NO_COLOR'):
        return False
    
    # Check if we're in a TTY
    if not sys.stdout.isatty():
        return False
    
    # On Windows, ANSI support is available in Windows 10+ (build 1511+)
    # PowerShell and CMD both support it natively
    if platform.system() == "Windows":
        # Windows 10+ should support ANSI codes
        # We can't easily detect the exact version, so we'll assume modern Windows
        # If it doesn't work, users can set NO_COLOR=1 or use --no-color
        return True
    
    # Linux/Mac should support ANSI codes
    return True


def colorize(text: str, color: str, bold: bool = False) -> str:
    """Wrap text in ANSI color codes if colors are supported."""
    if not supports_color():
        return text
    
    codes = [color]
    if bold:
        codes.append(Colors.BOLD)
    
    return ''.join(codes) + text + Colors.RESET


# Find project paths
SCRIPT_DIR = Path(__file__).parent.resolve()
PROJECT_DIR = SCRIPT_DIR.parent
SKETCH_NAME = PROJECT_DIR.name + ".ino"  # Must match parent folder name
SKETCH_PATH = PROJECT_DIR / SKETCH_NAME
BUILD_DIR = PROJECT_DIR / "Build"  # Output directory for binaries
CONFIG_PATH = SCRIPT_DIR / "config.json"

def load_config():
    """Load board configuration from config.json"""
    if not CONFIG_PATH.exists():
        print(colorize(f"ERROR: Config file not found: {CONFIG_PATH}", Colors.RED, bold=True))
        sys.exit(1)

    with open(CONFIG_PATH, "r") as f:
        return json.load(f)

def find_arduino_cli():
    """Find arduino-cli executable"""
    if shutil.which("arduino-cli"):
        return "arduino-cli"

    # Check common locations
    if platform.system() == "Windows":
        locations = [
            Path(os.environ.get("LOCALAPPDATA", "")) / "Programs/Arduino IDE/resources/app/lib/backend/resources/arduino-cli.exe",
            Path("C:/Program Files/Arduino IDE/resources/app/lib/backend/resources/arduino-cli.exe"),
        ]
    else:  # Linux/Mac
        locations = [
            Path.home() / ".local/bin/arduino-cli",
            Path("/usr/local/bin/arduino-cli"),
            Path("/usr/bin/arduino-cli"),
        ]

    for loc in locations:
        if loc.exists():
            return str(loc)

    return None

def run_command(cmd, description):
    """Run a command and handle errors"""
    print(f"\n{'='*60}")
    print(f"  {description}")
    print(f"{'='*60}")

    # Format command for readable display
    print("  Command:")
    print(f"    {cmd[0]}")
    i = 1
    while i < len(cmd):
        arg = cmd[i]
        if arg.startswith("--") and i + 1 < len(cmd) and not cmd[i + 1].startswith("-"):
            print(f"      {arg} {cmd[i + 1]}")
            i += 2
        elif arg.startswith("-") and len(arg) == 2 and i + 1 < len(cmd) and not cmd[i + 1].startswith("-"):
            print(f"      {arg} {cmd[i + 1]}")
            i += 2
        else:
            print(f"      {arg}")
            i += 1
    print()

    result = subprocess.run(cmd, capture_output=False)

    if result.returncode != 0:
        print(colorize(f"\n{description} FAILED (exit code {result.returncode})", Colors.RED, bold=True))
        return False

    print(colorize(f"\n{description} completed successfully", Colors.GREEN, bold=True))
    return True

def list_ports(cli_path):
    """List all available ports with board info"""
    result = subprocess.run(
        [cli_path, "board", "list", "--format", "json"],
        capture_output=True, text=True
    )

    print("\n=== Available Ports ===")
    
    if result.returncode != 0:
        print("  Failed to list ports")
        return []

    try:
        data = json.loads(result.stdout)
        boards = data if isinstance(data, list) else data.get("detected_ports", [])
        
        if not boards:
            print(colorize("  No boards detected", Colors.YELLOW))
            return []
        
        valid_ports = []
        for board in boards:
            if not isinstance(board, dict):
                continue
                
            # Extract port info
            port_info = board.get("port", {})
            if isinstance(port_info, dict):
                address = port_info.get("address", "")
                protocol = port_info.get("protocol", "")
                label = port_info.get("label", "")
            else:
                address = board.get("address", "") or board.get("port", "")
                protocol = ""
                label = ""
            
            # Extract board info
            matching = board.get("matching_boards", [])
            if matching:
                board_name = matching[0].get("name", "Unknown")
            else:
                board_name = "Unknown board"
            
            # Skip non-serial ports on Windows (usb: paths don't work)
            if platform.system() == "Windows" and not address.startswith("COM"):
                status = colorize("(not usable - need COM port)", Colors.YELLOW)
            else:
                status = ""
                valid_ports.append(address)
            
            # Colorize address (formatting may be slightly off with ANSI codes, but acceptable)
            colored_address = colorize(address, Colors.CYAN)
            print(f"  {colored_address:<20} {board_name} {status}")
            if label:
                print(f"               {label}")
        
        print()
        return valid_ports
        
    except (json.JSONDecodeError, KeyError, TypeError) as e:
        print(colorize(f"  Error parsing port list: {e}", Colors.RED))
        return []

def detect_port(cli_path):
    """Auto-detect board port, prioritizing recognized boards"""
    result = subprocess.run(
        [cli_path, "board", "list", "--format", "json"],
        capture_output=True, text=True
    )

    if result.returncode == 0:
        try:
            data = json.loads(result.stdout)
            # Handle different JSON structures from arduino-cli versions
            boards = data if isinstance(data, list) else data.get("detected_ports", [])

            recognized_ports = []  # Ports with known boards
            unknown_ports = []     # Ports with unknown boards
            
            for board in boards:
                if not isinstance(board, dict):
                    continue
                    
                port = board.get("port", {})
                if isinstance(port, dict):
                    address = port.get("address", "")
                else:
                    address = board.get("address", "") or board.get("port", "")

                # Check if valid port format
                is_valid = False
                if platform.system() == "Windows":
                    is_valid = address.startswith("COM")
                else:
                    is_valid = address.startswith("/dev/")
                
                if not is_valid:
                    continue
                
                # Check if board is recognized
                matching = board.get("matching_boards", [])
                if matching and matching[0].get("name"):
                    recognized_ports.append(address)
                else:
                    unknown_ports.append(address)
            
            # Prefer recognized boards over unknown
            if recognized_ports:
                return recognized_ports[0]
            if unknown_ports:
                return unknown_ports[0]

        except (json.JSONDecodeError, KeyError, TypeError):
            pass

    return "COM3" if platform.system() == "Windows" else "/dev/ttyACM0"

def check_core(cli_path, core_name):
    """Check if required core is installed"""
    result = subprocess.run(
        [cli_path, "core", "list"],
        capture_output=True, text=True
    )
    return core_name in result.stdout

def install_core(cli_path, core_name, core_url=""):
    """Install board core if missing"""
    print(colorize(f"\n{core_name} core not found. Installing...", Colors.YELLOW))

    if core_url:
        subprocess.run([
            cli_path, "config", "add", "board_manager.additional_urls",
            core_url
        ], capture_output=True)

    subprocess.run([cli_path, "core", "update-index"], capture_output=True)

    result = subprocess.run([cli_path, "core", "install", core_name])
    return result.returncode == 0

def main():
    parser = argparse.ArgumentParser(description="Build and upload EV firmware")
    parser.add_argument("--upload", "-u", action="store_true", help="Upload after compiling")
    parser.add_argument("--port", "-p", type=str, help="Serial port (auto-detect if not specified)")
    parser.add_argument("--ports", action="store_true", help="List available ports and exit")
    parser.add_argument("--verbose", "-v", action="store_true", help="Verbose output")
    parser.add_argument("--clean", action="store_true", help="Clean build (use if you see linker errors)")
    parser.add_argument("--no-color", action="store_true", help="Disable colored output")
    args = parser.parse_args()
    
    # Set global color flag
    global _color_enabled
    _color_enabled = not args.no_color
    
    # Handle --ports early (before config load)
    if args.ports:
        cli_path = find_arduino_cli()
        if not cli_path:
            print(colorize("ERROR: arduino-cli not found!", Colors.RED, bold=True))
            sys.exit(1)
        list_ports(cli_path)
        sys.exit(0)

    # Load board configuration
    config = load_config()
    board = config["board"]
    fqbn = board["fqbn"]
    fqbn_options = board.get("options", "")
    core_name = board["core"]
    core_url = board.get("core_url", "")

    # Build full FQBN string
    full_fqbn = f"{fqbn}:{fqbn_options}" if fqbn_options else fqbn

    print(f"{colorize('Board:', Colors.BOLD)} {config.get('description', fqbn)}")

    # Find arduino-cli
    cli_path = find_arduino_cli()
    if not cli_path:
        print(colorize("ERROR: arduino-cli not found!", Colors.RED, bold=True))
        print("\nInstall it or add to PATH:")
        print("  - Download: https://arduino.github.io/arduino-cli/latest/installation/")
        print("  - Or use Arduino IDE 2.x (includes arduino-cli)")
        sys.exit(1)

    print(f"{colorize('Using arduino-cli:', Colors.CYAN)} {cli_path}")

    # Check and install core if needed
    if not check_core(cli_path, core_name):
        if not install_core(cli_path, core_name, core_url):
            print(colorize(f"ERROR: Failed to install {core_name} core", Colors.RED, bold=True))
            sys.exit(1)

    # Verify sketch exists
    if not SKETCH_PATH.exists():
        print(colorize(f"ERROR: Sketch not found: {SKETCH_PATH}", Colors.RED, bold=True))
        sys.exit(1)

    print(f"{colorize('Project:', Colors.CYAN)} {PROJECT_DIR}")
    print(f"{colorize('Sketch:', Colors.CYAN)} {SKETCH_PATH}")

    # Create build directory
    BUILD_DIR.mkdir(exist_ok=True)

    # Build compile command
    compile_cmd = [
        cli_path, "compile",
        "--fqbn", full_fqbn,
        "--output-dir", str(BUILD_DIR),
        "--warnings", "more",
    ]

    # Add --clean flag only when requested (slower but avoids cache issues)
    if args.clean:
        compile_cmd.append("--clean")

    compile_cmd.append(str(PROJECT_DIR))

    if args.verbose:
        compile_cmd.append("--verbose")

    # Compile
    if not run_command(compile_cmd, "COMPILING"):
        sys.exit(1)

    # Show output files
    print(f"\n{colorize('--- Build Output', Colors.CYAN)} ({BUILD_DIR}) {colorize('---', Colors.CYAN)}")
    hex_file = BUILD_DIR / f"{SKETCH_NAME}.hex"
    elf_file = BUILD_DIR / f"{SKETCH_NAME}.elf"

    for f in [hex_file, elf_file]:
        if f.exists():
            size_kb = f.stat().st_size / 1024
            print(f"  {colorize(f.name, Colors.GREEN)}: {size_kb:.1f} KB")

    if hex_file.exists():
        print(f"\n  {colorize('Firmware:', Colors.BOLD)} {hex_file}")

    # Upload if requested
    if args.upload:
        port = args.port or detect_port(cli_path)
        print(f"\n{colorize('Using port:', Colors.CYAN)} {colorize(port, Colors.CYAN, bold=True)}")

        upload_cmd = [
            cli_path, "upload",
            "-p", port,
            "--fqbn", full_fqbn,
            "--input-dir", str(BUILD_DIR),
            str(PROJECT_DIR)
        ]
        if args.verbose:
            upload_cmd.append("--verbose")

        if not run_command(upload_cmd, "UPLOADING"):
            sys.exit(1)

    print("\n" + colorize("="*60, Colors.GREEN))
    print(f"  {colorize('BUILD COMPLETE', Colors.GREEN, bold=True)}")
    print(f"  {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}")
    print(colorize("="*60, Colors.GREEN) + "\n")

if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Execute demos for Doom port in a batch."""
import difflib
import os
import shutil
import subprocess
import sys
import time
import tomllib
import urllib.request
from argparse import ArgumentParser
from multiprocessing import Pool
from pathlib import Path, PurePath, PureWindowsPath
from zipfile import ZipFile

EXTRACT_DIR = "extract"
EXPECTED_DIR = "expected"
OUTPUT_DIR = "output"
CMD_BASE = ["-iwad", "miniwad.wad", "-nodraw", "-noblit", "-nosound", "-nogui"]


# ---------------------------------------------------------------------------
# Downloading
# ---------------------------------------------------------------------------

def download(url):
    """Download a file into a temporary archive and return its path."""
    response = urllib.request.urlopen(url)
    with open("tmp", "wb") as stream:
        stream.write(response.read())
    print(f"downloaded {url}", flush=True)
    return "tmp"


def extract(zip_path, filename):
    """Extract a file from a zip into EXTRACT_DIR, searching subfolders.

    The member is found by its basename when the archive nests it in
    subfolders, e.g. utakata.zip/UTAKATA/UTAKATA.wad.
    """
    with ZipFile(zip_path, "r") as zf:
        for member in zf.namelist():
            if PurePath(member).name == filename:
                with zf.open(member) as stream:
                    with open(Path(EXTRACT_DIR, filename), "wb") as out:
                        out.write(stream.read())
                return
    sys.exit(f"{filename} is not found in {zip_path}.")


def download_and_extract(record):
    """Download and unpack the wad and demo of a record."""
    if not Path(EXTRACT_DIR, record["wad"]).exists():
        zip_path = download(record["wad_url"])
        extract(zip_path, record["wad"])
        if "deh" in record:
            extract(zip_path, record["deh"])
        os.remove(zip_path)

    if not Path(EXTRACT_DIR, record["demo"]).exists():
        zip_path = download(record["demo_url"])
        extract(zip_path, record["demo"])
        os.remove(zip_path)


# ---------------------------------------------------------------------------
# Port execution
# ---------------------------------------------------------------------------

def build_command_line(record):
    """Build the argument list for running one demo."""
    cmd = []
    cmd += CMD_BASE
    cmd += ["-file", record["wad"]]
    if "deh" in record:
        cmd += ["-deh", record["deh"]]
    if "gameversion" in record:
        cmd += ["-complevel", "vanilla"]
        cmd += ["-gameversion", record["gameversion"]]
    cmd += ["-timedemo", record["demo"]]
    if "statdump" in record:
        cmd += ["-statdump", Path(OUTPUT_DIR, record["statdump"])]
    if "levelstat" in record:
        cmd += ["-levelstat"]
    return cmd


def call_port(args):
    """Worker entry point: run one demo and return (index, seconds)."""
    index, source_port, record = args
    cmd = [source_port] + build_command_line(record)

    start = time.monotonic()
    if "levelstat" in record:
        # -levelstat writes levelstat.txt into the current directory, so the
        # demo needs a working directory of its own.
        base_dir = record["levelstat"]
        Path(base_dir).mkdir(exist_ok=True)

        subprocess.run(cmd, cwd=base_dir, capture_output=True)

        path = Path(base_dir, "levelstat.txt")
        if not path.exists():
            with open(path, "w") as f:
                pass
        shutil.copyfile(path, Path(OUTPUT_DIR, record["levelstat"]))
        shutil.rmtree(base_dir)
    else:
        subprocess.run(cmd, capture_output=True)
    seconds = round(time.monotonic() - start, 1)
    return index, seconds


# ---------------------------------------------------------------------------
# Comparison
# ---------------------------------------------------------------------------

def normalize(line):
    """Strip all whitespace from a line, mimicking diff -w."""
    return "".join(line.split())


def compare_output(record):
    """Compare expected and actual output. Returns True on a difference."""
    if "levelstat" in record:
        name = record["levelstat"]
    else:
        name = record["statdump"]

    with open(Path(EXPECTED_DIR, name), "r") as f:
        expected = f.read().splitlines()
    with open(Path(OUTPUT_DIR, name), "r") as f:
        actual = f.read().splitlines()

    diff = list(difflib.unified_diff(
        [normalize(line) for line in expected],
        [normalize(line) for line in actual],
        lineterm=""
    ))

    if diff:
        print(f"name: {name}")
        sys.stdout.writelines("\n".join(diff) + "\n")
        return True
    return False


# ---------------------------------------------------------------------------
# Driver
# ---------------------------------------------------------------------------

def run_program(args):
    source_port = PurePath(args.source_port)
    if type(source_port) is PureWindowsPath:
        source_port = source_port.with_suffix(".exe")
    source_port = Path(source_port).resolve()
    if not source_port.exists():
        sys.exit(f"Doom port is not found: {source_port}")

    with open("config.toml", "rb") as stream:
        config = tomllib.load(stream)

    extract("miniwad.zip", "miniwad.wad")

    for record in config["demo"]:
        download_and_extract(record)

    os.environ["SDL_VIDEODRIVER"] = "dummy"
    os.environ["DOOMWADDIR"] = str(Path(Path().resolve(), EXTRACT_DIR))

    demos = config["demo"]
    tasks = [(n, source_port, record) for n, record in enumerate(demos)]
    with Pool(processes=args.jobs) as pool:
        for done, (index, seconds) in enumerate(pool.imap_unordered(call_port, tasks), 1):
            record = demos[index]
            print(f"[{done}/{len(demos)}] {record['demo']} ({record['wad']}) "
                  f"{seconds:.1f}s", flush=True)

    differences = False

    for record in config["demo"]:
        if compare_output(record):
            differences = True

    if differences:
        sys.exit(1)
    else:
        print("Success.")


if __name__ == "__main__":
    parser = ArgumentParser(description="Execute demos for Doom port in a batch.")
    parser.add_argument("--jobs", dest="jobs", default=1, type=int,
        help="Set the number of jobs.")
    parser.add_argument("--port", dest="source_port", default="doom", type=str,
        help="Path to Doom port.")
    args = parser.parse_args()
    run_program(args)

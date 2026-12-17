#!/usr/bin/env python3
"""Reproduce the editor migration inventory and headless data/save baseline.

The command check only detects static registration drift; classifications live
in the reviewed Markdown ledger. It is not an authorization implementation.
Measurements write into a new directory, never into the input project.
"""

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import re
import shlex
import statistics
import subprocess
import time

ROOT = Path(__file__).resolve().parent.parent
REGISTRATION_FILES = (
    "toolset_backend.cpp", "toolset_backend_editor_commands.cpp",
    "toolset_backend_shell_commands.cpp", "toolset_backend_property_commands.cpp",
    "toolset_backend_object_commands.cpp", "area_commands.cpp", "blueprint_commands.cpp",
    "blueprint_reference_commands.cpp", "browser_commands.cpp", "command_view.cpp",
)


def commands():
    result = []
    known = set(REGISTRATION_FILES) | {"command_bus.cpp", "script_commands.cpp"}
    for path in (ROOT / "tools/client").glob("*.cpp"):
        if path.name not in known and re.search(
                r"\b(?:register_command|register_blueprint_command)\s*\(|CommandSpec\s*\{",
                path.read_text()):
            raise RuntimeError(f"Review new command registration site: {path}")
    pattern = re.compile(
        r'(?:CommandSpec\{\s*(?:\.id\s*=\s*)?|'
        r'register_hidden_editor_command\(\s*|\badd\(\s*|'
        r'(?:CollectionRemovalCommand|WeatherCommand)\{\s*)"([^"\n]+)"')
    for name in REGISTRATION_FILES:
        path = ROOT / "tools/client" / name
        source = path.read_text()
        for match in pattern.finditer(source):
            result.append({"id": match[1], "file": str(path.relative_to(ROOT)),
                           "line": source.count("\n", 0, match.start()) + 1})
    if len({row["id"] for row in result}) != len(result):
        raise RuntimeError("Duplicate static command registration")
    return result


def stats(values):
    ordered = sorted(values)
    return {"count": len(values), "min": ordered[0],
            "median": statistics.median(ordered),
            "p95_nearest_rank": ordered[math.ceil(0.95 * len(ordered)) - 1],
            "max": ordered[-1]}


def area_row(path):
    value = json.loads(path.read_text())
    item_records = 0
    pending = [value]
    while pending:
        entry = pending.pop()
        if isinstance(entry, dict):
            item_records += "nwn1.propsets.ItemDescriptor" in entry
            pending.extend(entry.values())
        elif isinstance(entry, list):
            pending.extend(entry)
    return {"path": str(path), "bytes": path.stat().st_size,
            "width": value["width"], "height": value["height"],
            "tiles": len(value["tiles"]), "item_records": item_records,
            "objects": {key: len(value.get(key, [])) for key in (
                "creatures", "doors", "encounters", "items", "placeables",
                "sounds", "stores", "triggers", "waypoints")}}


def survey(project):
    files = sorted(path for path in project.rglob("*")
                   if path.is_file() and ".git" not in path.parts)
    areas = [area_row(path) for path in files if path.name.endswith(".caf.json")]
    assets = [{"path": str(path), "bytes": path.stat().st_size}
              for path in files if path.suffix != ".json"]
    return {"root": str(project), "file_count": len(files),
            "bytes": sum(path.stat().st_size for path in files), "areas": areas,
            "area_bytes": stats([row["bytes"] for row in areas]) if areas else None,
            "non_json_count": len(assets),
            "non_json_bytes": sum(row["bytes"] for row in assets),
            "largest_non_json": sorted(assets, key=lambda row: row["bytes"])[-5:]}


SAVE_PROBE = r'''

#include "object_document.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/ObjectManager.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

int main(int argc, char** argv)
{
    if (argc < 6) { return 2; }
    nw::init_logger(argc, argv);
    nw::kernel::config().set_paths(argv[1], argv[2]);
    nw::ConfigOptions options;
    options.profile = "nwn1";
    options.stdlib_path = argv[3];
    nw::kernel::config().initialize(std::move(options));
    nw::kernel::services().start();
    nlohmann::json rows = nlohmann::json::array();
    bool failed = false;
    for (int index = 5; index < argc; ++index) {
        nlohmann::json row{{"source", argv[index]}, {"changed_rows", 1}};
        auto* area = nw::kernel::objects().make<nw::Area>();
        try {
            std::ifstream input(argv[index]);
            const auto source = nlohmann::json::parse(input);
            if (!area || !nw::deserialize(area, source)) {
                throw std::runtime_error("Area deserialization failed");
            }
            const auto target = std::filesystem::path(argv[4]) / (std::to_string(index) + ".caf.json");
            std::ofstream(target) << "{}";
            std::vector<double> elapsed;
            std::string error;
            nlohmann::json expected;
            // One warmup, then 20 replacements of the same file. Change only
            // an authored comment, outside the timed save. No derived-map work.
            for (int sample = -1; sample < 20; ++sample) {
                area->comments = "editor audit " + std::to_string(sample);
                const auto begin = std::chrono::steady_clock::now();
                const bool saved = nw::toolset::save_live_area_json_atomic(
                    area->handle(), target, error);
                const auto end = std::chrono::steady_clock::now();
                if (!saved) { throw std::runtime_error(error); }
                if (sample >= 0) {
                    elapsed.push_back(std::chrono::duration<double, std::milli>(end - begin).count());
                }
            }
            nw::serialize(area, expected);
            std::ifstream saved(target);
            const auto actual = nlohmann::json::parse(saved);
            if (actual != expected) { throw std::runtime_error("Saved native snapshot differs"); }
            auto* reopened = nw::kernel::objects().make<nw::Area>();
            bool roundtrip = reopened && nw::deserialize(reopened, actual);
            if (roundtrip) {
                nlohmann::json reserialized;
                nw::serialize(reopened, reserialized);
                roundtrip = reserialized == expected;
            }
            if (reopened) { nw::kernel::objects().destroy(reopened->handle()); }
            if (!roundtrip) { throw std::runtime_error("Reloaded native snapshot differs"); }
            row["save_ms"] = elapsed;
            row["saved_bytes"] = std::filesystem::file_size(target);
            row["native_roundtrip_equal"] = true;
            // Explicitly report load-time normalization separately from save
            // correctness. The input can be an older native project schema.
            auto normalized_source = source;
            normalized_source["comments"] = area->comments;
            row["input_json_equal_except_comment"] = normalized_source == expected;
        } catch (const std::exception& error) {
            row["error"] = error.what();
            failed = true;
        }
        if (area) { nw::kernel::objects().destroy(area->handle()); }
        rows.push_back(std::move(row));
    }
    std::ofstream(std::filesystem::path(argv[4]) / "native-saves.json") << rows.dump(2) << '\n';
    nw::kernel::services().shutdown();
    return failed ? 1 : 0;
}
'''


def native_save_probe(build, output, areas):
    # Reuse the configured compiler options and existing libraries. No CMake or
    # production source changes, and no test object files enter the probe.
    database = json.loads((build / "compile_commands.json").read_text())
    entry = next(row for row in database if row["file"].endswith("/tests/rollnw_client_documents.cpp"))
    source = output / "save_probe.cpp"
    source.write_text(SAVE_PROBE)
    obj = output / "save_probe.o"
    compile_args = shlex.split(entry["command"])
    compile_args[compile_args.index("-o") + 1] = str(obj)
    compile_args[compile_args.index("-c") + 1] = str(source)
    with (output / "probe-build.log").open("w") as log:
        subprocess.run(compile_args, cwd=entry["directory"], check=True, stdout=log, stderr=log)
        lines = subprocess.check_output(["ninja", "-C", str(build), "-t", "commands", "rollnw_test"], text=True).splitlines()
        link = next(line for line in lines if " -o tests/rollnw_test " in line)
        args = shlex.split(link)
        start = args.index("&&") + 1 if "&&" in args else 0
        end = args.index("&&", start) if "&&" in args[start:] else len(args)
        args = [arg for arg in args[start:end]
                if not arg.endswith(".o") and "--dependency-file=" not in arg]
        args[args.index("-o") + 1] = str(output / "save_probe")
        args.insert(args.index("-o"), str(obj))
        args.append(f"-Wl,-rpath,{build / 'gns/lib'}")
        subprocess.run(args, cwd=build, check=True, stdout=log, stderr=log)
    with (output / "probe-run.log").open("w") as log:
        result = subprocess.run([str(output / "save_probe"), str(ROOT / "nwn"),
                                 str(ROOT / "tests/test_data/user"),
                                 str(ROOT / "lib/nw/smalls/scripts"), str(output), *areas],
                                cwd=ROOT, stdout=log, stderr=log)
    rows = json.loads((output / "native-saves.json").read_text())
    for row in rows:
        if "save_ms" in row:
            row["save_ms_summary"] = stats(row["save_ms"])
    return {"exit_code": result.returncode, "rows": rows}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-ledger", action="store_true")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--project", type=Path, help="Read-only real-project sample")
    parser.add_argument("--build", type=Path, default=ROOT / "build-server")
    parser.add_argument("--client", type=Path, default=ROOT / "build/tools/client/rollnw-client")
    args = parser.parse_args()
    catalog = commands()
    if args.check_ledger:
        ledger = (ROOT / "issues/server-editor-coverage.md").read_text()
        missing = [row["id"] for row in catalog if f'`{row["id"]}`' not in ledger]
        if missing:
            raise SystemExit("Unclassified static commands: " + ", ".join(missing))
        print(f"All {len(catalog)} static command IDs are present in the reviewed ledger.")
        if args.output is None:
            return
    if args.output is None:
        parser.error("--output is required for measurements")
    if args.project and not (args.project / "shared").is_dir():
        parser.error("--project must contain a shared resource directory")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {"schema": 1, "platform": platform.platform(),
              "revision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
              "commands": catalog, "client_build": json.loads(subprocess.check_output(
                  [str(args.client.resolve()), "--build-info"], text=True)),
              "source_sha256": {row["file"]: hashlib.sha256((ROOT / row["file"]).read_bytes()).hexdigest()
                                for row in catalog}, "imports": []}
    environment = os.environ.copy()
    environment.update(NWN_ROOT=str(ROOT / "nwn"), NWN_HOME=str(ROOT / "tests/test_data/user"))
    areas = []
    for name in ("DockerDemo.mod", "transforms.mod"):
        target = output / Path(name).stem
        command = [str(args.client.resolve()), "import",
                   str(ROOT / "tests/test_data/user/modules" / name), str(target)]
        with (output / (name + ".log")).open("w") as log:
            begin = time.perf_counter()
            subprocess.run(command, env=environment, cwd=ROOT, stdout=log, stderr=log, check=True)
            elapsed = (time.perf_counter() - begin) * 1000
        row = survey(target)
        row.update(input=name, process_wall_ms=elapsed)
        report["imports"].append(row)
        areas.extend(entry["path"] for entry in row["areas"])
    if args.project:
        report["project"] = survey(args.project.resolve() / "shared")
        rows = sorted(report["project"]["areas"], key=lambda row: row["bytes"])
        if rows:
            chosen = [rows[(len(rows) - 1) // 2], rows[-1], max(rows, key=lambda row: row["tiles"])]
            areas.extend(dict.fromkeys(row["path"] for row in chosen))
    report["native_saves"] = native_save_probe(args.build.resolve(), output, areas)
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(output / "report.json")
    if report["native_saves"]["exit_code"]:
        raise SystemExit("Some native saves failed; see report and probe-run.log")


if __name__ == "__main__":
    main()

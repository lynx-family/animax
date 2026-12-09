#!/usr/bin/env python3
# Copyright 2025 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.
# cspell:words libjsoncpp libfreetype
import os
import subprocess
import shutil


def run(cmd, cwd=None):
    print(f"Running: {' '.join(cmd)} (cwd={cwd})")
    subprocess.run(cmd, cwd=cwd, check=True)


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Build skity wasm library")
    parser.add_argument("skity_root", help="Path to third_party/skity")
    parser.add_argument("output_root", help="Output root for libskity.a etc")
    parser.add_argument("--debug", action="store_true", help="Build in debug mode (default is release)")    
    args = parser.parse_args()
    skity_root = os.path.abspath(args.skity_root)
    output_lib_root = os.path.abspath(args.output_root)
    nested_skity_dir = os.path.join(skity_root, "skity")
    skity_dir = (
        nested_skity_dir
        if os.path.isfile(os.path.join(nested_skity_dir, "CMakeLists.txt"))
        else skity_root
    )
    out_dir = os.path.join(skity_dir, "out/cmake_wasm")
    libraries = {
        "libskity-capi.a": "module/capi/libskity-capi.a",
        "libskity.a": "libskity.a",
        "libwgsl-cross.a": "module/wgx/libwgsl-cross.a",
        "libjsoncpp.a": "third_party/jsoncpp/src/lib_json/libjsoncpp.a",
        "libfreetype2.a": "src/libfreetype2.a",
    }
    build_type = "Debug" if args.debug else "Release"
    if os.path.exists(out_dir):
        shutil.rmtree(out_dir)
    run([
        "emcmake", "cmake", "-B", out_dir,
        "-DSKITY_EXAMPLE=OFF",
        "-DSKITY_TEST=OFF",
        "-DSKITY_CODEC_MODULE=OFF",
        "-DSKITY_IO_MODULE=OFF",
        "-DCMAKE_POLICY_VERSION_MINIMUM=3.5",
        f"-DCMAKE_BUILD_TYPE={build_type}",
    ], cwd=skity_dir)
    run([
        "cmake", "--build", out_dir,
        "--target", "skity", "skity-capi", "--parallel", "6",
    ], cwd=skity_dir)
    os.makedirs(output_lib_root, exist_ok=True)
    for name, relative_path in libraries.items():
        source = os.path.join(out_dir, relative_path)
        destination = os.path.join(output_lib_root, name)
        shutil.copy2(source, destination)
        print(f"Copied {source} to {destination}")
if __name__ == "__main__":
    main()

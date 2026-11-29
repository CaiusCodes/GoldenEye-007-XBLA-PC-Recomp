#!/usr/bin/env python3
"""Merges native renderer pipeline recipes into packaging/native_pipelines.txt.

The native renderer records every pipeline it makes, with the stages (levels,
front end) it was used in, to <saves>/native_shaders/pipelines.bin. The release
ships the ones recorded playing the game as native_pipelines.txt, so that a
first visit to a level builds its pipelines while the level loads instead of
stuttering (ge_native_gpu.cpp, "pipeline recipes").

A recipe is a pair of shader hashes plus render states and the vertex layout:
no game data. Records already in the text file keep their place (the order is
the order the game first used them); new ones are appended.

usage: export_pipeline_recipes.py pipelines.bin [more.bin ...] [-o packaging/native_pipelines.txt]
"""
import argparse
import os
import struct
import sys

MAGIC = b"GEPIPES\0"
VERSION = 1          # kRecipeVersion in ge_native_gpu.cpp
RECORD_BYTES = 176   # sizeof(RecipeRecord): PipeRecipe (168) + stage + reserved
HEADER = "GEPIPES {} {}".format(VERSION, RECORD_BYTES)


def read_bin(path):
    data = open(path, "rb").read()
    if len(data) < 16 or data[:8] != MAGIC:
        sys.exit("{}: not a pipeline recipe file".format(path))
    version, size = struct.unpack_from("<II", data, 8)
    if version != VERSION or size != RECORD_BYTES:
        sys.exit("{}: recipe version {} / {} bytes, this tool writes {} / {}".format(
            path, version, size, VERSION, RECORD_BYTES))
    body = data[16:]
    return [body[i:i + RECORD_BYTES] for i in range(0, len(body) - RECORD_BYTES + 1, RECORD_BYTES)]


def read_text(path):
    records, header = [], False
    if not os.path.exists(path):
        return records
    for line in open(path, encoding="ascii"):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        if not header:
            if line != HEADER:
                sys.exit("{}: header '{}', expected '{}'".format(path, line, HEADER))
            header = True
            continue
        rec = bytes.fromhex(line)
        if len(rec) != RECORD_BYTES:
            sys.exit("{}: bad record line".format(path))
        records.append(rec)
    return records


def key(rec):
    # A record is a recipe used in a stage; the reserved tail is not part of it.
    return rec[:172]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("inputs", nargs="+", help="pipelines.bin files recorded by the game")
    ap.add_argument("-o", "--output", default=os.path.join(os.path.dirname(__file__), "..", "packaging",
                                                           "native_pipelines.txt"))
    args = ap.parse_args()
    records = read_text(args.output)
    seen = {key(r) for r in records}
    before = len(records)
    for path in args.inputs:
        for rec in read_bin(path):
            if key(rec) not in seen:
                seen.add(key(rec))
                records.append(rec[:172] + b"\0\0\0\0")
    stages = {struct.unpack_from("<I", r, 168)[0] for r in records}
    pipelines = {r[:168] for r in records}
    with open(args.output, "w", encoding="ascii", newline="\n") as out:
        out.write("# GoldenEye 007 XBLA PC Recomp: native renderer pipeline recipes, recorded playing the game.\n")
        out.write("# The renderer builds these ahead while a level loads (ge_native_gpu.cpp, \"pipeline recipes\").\n")
        out.write("# Shader hashes, render states and vertex layouts only: no game data. Made by\n")
        out.write("# tools/export_pipeline_recipes.py from the game's native_shaders/pipelines.bin.\n")
        out.write(HEADER + "\n")
        for rec in records:
            out.write(rec.hex() + "\n")
    print("{}: {} records ({} new), {} pipelines, {} stages".format(
        os.path.normpath(args.output), len(records), len(records) - before, len(pipelines), len(stages)))


if __name__ == "__main__":
    main()

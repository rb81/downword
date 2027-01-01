#!/usr/bin/env python3
import argparse
import pathlib
import re
import sys

TAG = re.compile(r"v[0-9]+\.[0-9]+\.[0-9]+\Z")
COMMIT = re.compile(r"[0-9a-f]{40}\Z")
MODULE = re.compile(r"(?ms)^  - name: downword\n(?:(?!^  - name: ).)*")
TAG_LINE = re.compile(r"(?m)^(        tag: )(\S+)$")
COMMIT_LINE = re.compile(r"(?m)^(        commit: )(\S+)$")
URL_LINE = re.compile(r"(?m)^        url: https://github\.com/rb81/downword$")


def source(manifest):
    modules = list(MODULE.finditer(manifest))
    if len(modules) != 1:
        raise ValueError("Expected exactly one downword module")
    module = modules[0]
    text = module.group()
    tags = list(TAG_LINE.finditer(text))
    commits = list(COMMIT_LINE.finditer(text))
    if len(tags) != 1 or len(commits) != 1 or len(URL_LINE.findall(text)) != 1:
        raise ValueError("Expected one tag, commit, and upstream URL in downword module")
    return module, tags[0].group(2), commits[0].group(2)


def validate(tag, commit):
    if not TAG.fullmatch(tag) or not COMMIT.fullmatch(commit):
        raise ValueError("Expected a release tag and a full lowercase commit hash")


def update(manifest, tag, commit):
    validate(tag, commit)
    module, _, _ = source(manifest)
    text = TAG_LINE.sub(lambda m: m.group(1) + tag, module.group())
    text = COMMIT_LINE.sub(lambda m: m.group(1) + commit, text)
    return manifest[:module.start()] + text + manifest[module.end():]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("command", choices=["read", "update"])
    parser.add_argument("manifest", type=pathlib.Path)
    parser.add_argument("--tag")
    parser.add_argument("--commit")
    args = parser.parse_args()
    try:
        text = args.manifest.read_text(encoding="utf-8")
        if args.command == "read":
            _, tag, commit = source(text)
            validate(tag, commit)
            print(tag, commit)
        else:
            if not args.tag or not args.commit:
                parser.error("update requires --tag and --commit")
            args.manifest.write_text(update(text, args.tag, args.commit), encoding="utf-8")
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 맥에서 짓는다. 지금 SDK 에는 armv7 라이브러리 목록이 없어 쓰는 이름만 적은 목록(tbd)을 직접 만든다. 인자: 결과 폴더
set -e
H="$(cd "$(dirname "$0")" && pwd)"; W="$1"
tbd() { printf -- "--- !tapi-tbd-v3\narchs: [ armv7 ]\nplatform: ios\ninstall-name: '%s'\nexports:\n  - archs: [ armv7 ]\n    symbols: [ %s ]\n...\n" "$2" "$3" > "$W/$1.tbd"; }
tbd System /usr/lib/libSystem.B.dylib "_write, _strlen, _exit, dyld_stub_binder"
tbd CF /System/Library/Frameworks/CoreFoundation.framework/CoreFoundation "_CFPropertyListCreateXMLData, _CFDataGetBytePtr, _CFDataGetLength"
tbd IOKit /System/Library/Frameworks/IOKit.framework/Versions/A/IOKit "_IORegistryEntryFromPath, _IORegistryEntryCreateCFProperties, _IOServiceMatching, _IOServiceGetMatchingService"
xcrun clang -target armv7-apple-ios6.0 -marm -Os -ffreestanding -fno-stack-protector -c "$H/regdump.c" -o "$W/regdump.o"
xcrun ld -arch armv7 -platform_version ios 6.0 6.0 -e _main -o "$W/regdump" "$W/regdump.o" "$W/System.tbd" "$W/CF.tbd" "$W/IOKit.tbd"

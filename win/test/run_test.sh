#!/bin/bash
#
#  Copyright 2016 CUBRID Corporation
#
#   Licensed under the Apache License, Version 2.0 (the "License");
#   you may not use this file except in compliance with the License.
#   You may obtain a copy of the License at
#
#       http://www.apache.org/licenses/LICENSE-2.0
#
#   Unless required by applicable law or agreed to in writing, software
#   distributed under the License is distributed on an "AS IS" BASIS,
#   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#   See the License for the specific language governing permissions and
#   limitations under the License.
#

#
# The Linux counterpart of run_test.ps1: compiles every test under testcases/ against a
# driver that ./build.sh already installed and runs them.
#
# Each test is built the way anything consuming the package is: include/cas_cci.h to
# compile and lib/libcascci.so to link and run. The library directory is put on the
# run path of each test, so the tests always load the driver under --prefix rather than
# one found through LD_LIBRARY_PATH or the system.
#
# Every .c file under testcases/ is a test. It takes the config file as argv[1] and
# returns 0 when it passes, so adding a case is a matter of dropping a file in that
# folder - nothing here needs to change. The cases are shared with run_test.ps1.
#

set -u

test_dir=$(cd "$(dirname "$0")" && pwd)
source_dir=$(cd "$test_dir/../.." && pwd)
case_dir="$test_dir/testcases"

prefix="$source_dir/build_x86_64_release/output"
config="$test_dir/cci_test.conf"
name='*'
build_only=0
cc=${CC:-gcc}

function show_usage ()
{
  cat << EOF
Usage: $0 [OPTIONS]

 OPTIONS
  -p, --prefix DIR   Install prefix holding include and lib, what ./build.sh installs into.
                     [default: build_x86_64_release/output under the source tree]
                     For a debug build: build_x86_64_debug/output
  -c, --config FILE  Server settings. [default: cci_test.conf next to this script]
  -n, --name GLOB    Wildcard picking which testcases to run, matched against the file
                     name without .c. [default: *, meaning every case]
  -b, --build-only   Compile the tests but do not run them.
  -h, --help         Show this help message and exit.

 The compiler is gcc unless CC says otherwise.

 EXAMPLES
  $0
  $0 -n basic_test
  $0 -p ../../build_x86_64_debug/output -n 'timestamptz*'
EOF
}

while [ $# -gt 0 ]; do
  case "$1" in
    -p|--prefix)
      [ $# -ge 2 ] || { echo "ERROR: $1 needs a value."; exit 1; }
      prefix=$2; shift 2 ;;
    -c|--config)
      [ $# -ge 2 ] || { echo "ERROR: $1 needs a value."; exit 1; }
      config=$2; shift 2 ;;
    -n|--name)
      [ $# -ge 2 ] || { echo "ERROR: $1 needs a value."; exit 1; }
      name=$2; shift 2 ;;
    -b|--build-only)
      build_only=1; shift ;;
    -h|--help)
      show_usage; exit 0 ;;
    *)
      echo "ERROR: unknown option [$1]."
      show_usage
      exit 1 ;;
  esac
done

if [ ! -d "$prefix" ]; then
  echo "ERROR: the install prefix [$prefix] does not exist. Run ./build.sh first."
  exit 1
fi
prefix=$(cd "$prefix" && pwd)
inc_dir="$prefix/include"
lib_dir="$prefix/lib"

for needed in "$inc_dir/cas_cci.h" "$lib_dir/libcascci.so" "$config" "$case_dir"; do
  if [ ! -e "$needed" ]; then
    echo "ERROR: [$needed] is missing. Run ./build.sh first."
    exit 1
  fi
done

if ! command -v "$cc" > /dev/null 2>&1; then
  echo "ERROR: the compiler [$cc] was not found."
  exit 1
fi

cases=()
for f in "$case_dir"/$name.c; do
  [ -f "$f" ] && cases+=("$f")
done
if [ ${#cases[@]} -eq 0 ]; then
  echo "ERROR: no test source matching [$name.c] under [$case_dir]."
  exit 1
fi

out_dir="$test_dir/out/linux"
mkdir -p "$out_dir"

case_names=$(for f in "${cases[@]}"; do basename "$f" .c; done | paste -sd, - | sed 's/,/, /g')
echo "=========================================================="
echo " testcases     : ${#cases[@]} ($case_names)"
echo " driver        : $prefix"
echo "                 $(basename "$(readlink -f "$lib_dir/libcascci.so")")"
echo " compiler      : $cc"
echo " config        : $config"
echo " build dir     : $out_dir"
echo "=========================================================="

names=()
statuses=()
exits=()

for src in "${cases[@]}"; do
  base=$(basename "$src" .c)
  exe="$out_dir/$base"

  echo ""
  echo "---------- $base.c ----------"

  "$cc" -Wall -O0 -g -I "$inc_dir" -o "$exe" "$src" -L "$lib_dir" -lcascci -Wl,-rpath,"$lib_dir"
  rc=$?
  if [ $rc -ne 0 ]; then
    echo "  compiling $base.c failed (exit $rc)."
    names+=("$base"); statuses+=("BUILD FAILED"); exits+=($rc)
    continue
  fi

  if [ $build_only -eq 1 ]; then
    echo "  built $exe"
    names+=("$base"); statuses+=("BUILT"); exits+=(0)
    continue
  fi

  echo ""
  "$exe" "$config"
  rc=$?
  if [ $rc -eq 0 ]; then
    status=PASS
  else
    status=FAIL
  fi
  names+=("$base"); statuses+=("$status"); exits+=($rc)
done

echo ""
echo "========================== summary ======================="
failed=0
for i in "${!names[@]}"; do
  tail=""
  if [ "${exits[$i]}" -ne 0 ]; then
    tail=" (exit ${exits[$i]})"
    failed=$((failed + 1))
  fi
  printf "  %-28s %s%s\n" "${names[$i]}" "${statuses[$i]}" "$tail"
done
echo "=========================================================="

if [ $failed -eq 0 ]; then
  echo "All ${#names[@]} test(s) passed."
  exit 0
fi
echo "$failed of ${#names[@]} test(s) failed."
exit 1

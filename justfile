# Build, upload and run programs on the GECKO5 / OR1300 board.
#   just run 02-camera-profiling-compiler-and-cache
#   just run 02-camera-profiling-compiler-and-cache idle=0     # log until Ctrl-C

port := env("FPGA_PORT", "/dev/ttyUSB1")
# BIOS command that starts the loaded program (this bitstream's BIOS uses "$")
start := env("FPGA_START", "**")

# list available programs
default:
    @just --list
    @echo "programs:"; ls -1 soc | grep -v or1300 | sed 's/^/  /'

# build a program (directory name under soc/)
build program:
    make -C soc/{{program}} -s mem

# build, upload, start and log a program; idle = seconds without output before stopping (0 = until Ctrl-C)
run program idle="10": (build program)
    #!/usr/bin/env bash
    set -euo pipefail
    project=$(sed -n 's/^PROJECT *= *//p' soc/{{program}}/Makefile)
    mkdir -p logs
    logfile="logs/{{program}}-$(date +%Y%m%d-%H%M%S).log"
    python3 tools/fpga-run.py "bin/$project.cmem" --port {{port}} --start "{{start}}" --idle {{idle}} --log "$logfile"

# upload and run an existing .cmem without building
upload cmem idle="10":
    python3 tools/fpga-run.py {{cmem}} --port {{port}} --start "{{start}}" --idle {{idle}}

# remove the build directory of a program
clean program:
    rm -rf soc/{{program}}/build-release soc/{{program}}/build-debug

#!/usr/bin/env bash
# One-line wrapper for the host test harness (Phase 0.6) so running it doesn't
# require remembering `-f Makefile.host` or being in the project root already.
cd "$(dirname "$0")/.." && make -f Makefile.host test

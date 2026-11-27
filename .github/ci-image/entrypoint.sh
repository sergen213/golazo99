#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# golazo99-ci container start: RAM work areas, register the runner once (/data/.runner), run it.
set -euo pipefail
mkdir -p /ci
mountpoint -q /ci || mount -t tmpfs -o size="${CI_TMPFS_SIZE:-64g}" tmpfs /ci # job workspaces + builds
mountpoint -q /tmp || mount -t tmpfs -o size=16g tmpfs /tmp
cd /data
[ -s .runner ] || act_runner register --no-interactive --config config.yaml --instance "$GITEA_INSTANCE_URL" \
    --token "$GITEA_RUNNER_REGISTRATION_TOKEN" --name "${GITEA_RUNNER_NAME:-golazo99-ci}" --labels arch-ci:host
exec act_runner daemon --config config.yaml

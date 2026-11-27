# CI environment (`golazo99-ci`)

`ci.yml` jobs run on the label `arch-ci`, served by one long-lived container on the CI server
(192.168.2.214), built from this directory. Packages are installed once in the image; job workspaces and
build trees live in RAM (`/ci`, `/tmp` are tmpfs), so a CI run neither downloads packages nor writes to the
server's disk. Build trees are not kept between jobs (each job builds from scratch, in RAM).

Server layout (managed through 1Panel):

| Path | Content |
|---|---|
| `/opt/golazo99-ci/image/` | build context: `Dockerfile`, `entrypoint.sh`, `deps.sh` (copy of `.github/scripts/deps.sh`) |
| `/opt/golazo99-ci/data/` | `config.yaml` (this directory's), `.runner` (registration, written on first start) |

Container `golazo99-ci`: image `golazo99-ci:latest`, host network (ufw drops container-to-host traffic to
Gitea), privileged (tmpfs mounts, AppImage tooling), restart unless-stopped, bind `/opt/golazo99-ci/data` →
`/data`, env `GITEA_INSTANCE_URL=http://192.168.2.214:3660`, `GITEA_RUNNER_REGISTRATION_TOKEN` (a
registration token of the `sergengg/golazo99` repository, only read while `/data/.runner` is missing).

Updating packages (when `deps.sh` changes, or to pick up Arch updates): copy `deps.sh` and this directory's
files to `/opt/golazo99-ci/image/`, rebuild the image (1Panel: Containers → Images → Build, Dockerfile path
`/opt/golazo99-ci/image/Dockerfile`, tag `golazo99-ci:latest`) and recreate the container with the settings
above. `/data/.runner` survives, so the runner keeps its registration. Restarting the container also empties
the RAM work areas.

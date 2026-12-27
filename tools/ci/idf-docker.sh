#!/bin/sh
# Run one ESP-IDF command for this repository inside the IDF image on a Gitea
# Actions runner.
#
# Why not jobs.<id>.container = espressif/idf: the runner executes every step
# with docker exec inside the job container, and actions/checkout needs Node,
# which the ESP-IDF image does not ship. A job that pins the IDF image therefore
# dies before its first real step. The job stays on the runner image, which has
# Node, and the build runs in a sibling container instead - the runner config
# mounts the Docker socket, so docker is reachable from a step.
#
# --volumes-from, not -v: the workspace path a step sees (/workspace/...) is
# local to the job container, and the daemon would otherwise resolve it against
# the host's filesystem. Reusing the job container's mounts keeps every path
# identical, and sharing its network namespace keeps component downloads working.
set -eu

image=${IDF_IMAGE:?IDF_IMAGE must name the ESP-IDF image to build in}
job=${HOSTNAME:-$(hostname)}

command -v docker >/dev/null || { echo "docker is not available in this job" >&2; exit 1; }
docker info >/dev/null || { echo "the Docker daemon is not reachable from this job" >&2; exit 1; }

exec docker run --rm \
	--volumes-from "$job" \
	--network "container:$job" \
	-w "$PWD" \
	-e HOME=/tmp \
	-e IDF_TARGET="${IDF_TARGET:-}" \
	"$image" \
	bash -c 'set -euo pipefail; . "$IDF_PATH/export.sh" >/dev/null; exec "$@"' bash "$@"

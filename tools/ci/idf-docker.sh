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

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
job=${HOSTNAME:-$(hostname)}

# The tag belongs to deps.lock, not to the workflow: this is the job shape that cannot
# compute container.image, so the image is named here and the version is asserted inside
# the container, where the lock's [idf] entry is the only source of the expectation.
# IDF_IMAGE still overrides, for a bisect or a local run against a different tag.
image=${IDF_IMAGE:-}
if [ -z "$image" ]; then
    image=$(sh "$here/deps.sh" image idf)
fi

command -v docker >/dev/null || { echo "docker is not available in this job" >&2; exit 1; }
docker info >/dev/null || { echo "the Docker daemon is not reachable from this job" >&2; exit 1; }

exec docker run --rm \
	--volumes-from "$job" \
	--network "container:$job" \
	-w "$PWD" \
	-e HOME=/tmp \
	-e IDF_TARGET="${IDF_TARGET:-}" \
	-e COGITOR_DEPS_SH="$here/deps.sh" \
	"$image" \
	bash -c 'set -euo pipefail; . "$IDF_PATH/export.sh" >/dev/null
	         sh "$COGITOR_DEPS_SH" verify idf
	         exec "$@"' bash "$@"

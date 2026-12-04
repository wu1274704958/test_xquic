#!/bin/sh
set -eu
if [ "$#" -ne 3 ]; then
    echo "Usage: $0 <mqas-repository> <boringssl-repository> <abseil-repository>" >&2
    exit 2
fi
mqas=$(cd "$1" && pwd)
boringssl=$(cd "$2" && pwd)
abseil=$(cd "$3" && pwd)
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
context="${MQAS_DOCKER_CONTEXT:-$PWD/mqas-docker-context}"
mkdir -p "$context/mqas" "$context/vendor/boringssl" "$context/vendor/abseil" "$context/cmake"
export_repo() {
    mkdir -p "$2"
    git -C "$1" archive HEAD | tar -x -C "$2"
}
export_repo "$mqas" "$context/mqas"
# Include the Linux compatibility fixes from the working tree when they have
# not yet been committed.
for file in mqas/src/core/stream.cpp mqas/src/comm/uuid.cpp mqas/src/tools/datagram_buffer.cpp mqas/include/mqas/core/proto/simple.impl.hpp mqas/include/mqas/core/engine_base.impl.hpp mqas/include/mqas/core/sub_engine.impl.hpp mqas/include/mqas/tools/model/relay_model.h; do
    cp "$mqas/$file" "$context/mqas/$file"
done
for submodule in third_party/lsquic third_party/easyloggingpp third_party/protobuf; do
    export_repo "$mqas/$submodule" "$context/mqas/$submodule"
done
for submodule in src/liblsquic/ls-qpack src/lshpack; do
    export_repo "$mqas/third_party/lsquic/$submodule" "$context/mqas/third_party/lsquic/$submodule"
done
export_repo "$boringssl" "$context/vendor/boringssl"
export_repo "$abseil" "$context/vendor/abseil"
cp "$here/Dockerfile" "$here/compose.yaml" "$context/"
cp "$here"/cmake/*.cmake "$context/cmake/"
echo "Build context: $context"

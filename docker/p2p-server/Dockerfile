ARG BASE_IMAGE=nginx:stable
FROM ${BASE_IMAGE} AS build
ENV DEBIAN_FRONTEND=noninteractive
RUN rm -f /etc/apt/sources.list.d/* && \
    printf 'deb http://mirrors.aliyun.com/debian trixie main\ndeb http://mirrors.aliyun.com/debian-security trixie-security main\n' > /etc/apt/sources.list && \
    apt-get update && apt-get install -y --no-install-recommends \
    build-essential cmake ninja-build perl golang-go pkg-config ca-certificates \
    libuv1-dev libtoml11-dev libsigc++-3.0-dev libboost-dev zlib1g-dev && \
    rm -rf /var/lib/apt/lists/*
COPY vendor/boringssl /src/boringssl
RUN cmake -S /src/boringssl -B /build/boringssl -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DCMAKE_INSTALL_PREFIX=/opt/boringssl -DBUILD_SHARED_LIBS=ON -DBUILD_TESTING=OFF && \
    cmake --build /build/boringssl --parallel 2 && cmake --install /build/boringssl
ENV LD_LIBRARY_PATH=/opt/boringssl/lib
COPY vendor/abseil /src/abseil
RUN cmake -S /src/abseil -B /build/abseil -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DCMAKE_CXX_STANDARD=20 -DABSL_PROPAGATE_CXX_STD=ON -DABSL_ENABLE_INSTALL=ON \
    -DCMAKE_INSTALL_PREFIX=/opt/abseil && \
    cmake --build /build/abseil --parallel 2 && cmake --install /build/abseil
COPY cmake/ /opt/cmake-compat/
COPY mqas /src/mqas
RUN --mount=type=cache,target=/build/mqas sed -i 's/\r$//' /src/mqas/third_party/lsquic/include/lsquic.h && \
    cmake -S /src/mqas -B /build/mqas -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_MQAS_EXAMPLES=ON -DBUILD_P2P_VOICE=OFF \
    -DHAVE_SSL_PROVIDE_QUIC_DATA=1 -DSSL_PATH=/opt/boringssl -DLIBSSL_DIR=/opt/boringssl/lib -DCMAKE_REQUIRED_INCLUDES=/opt/boringssl/include -DCMAKE_PREFIX_PATH="/opt/abseil;/opt/cmake-compat" && \
    cmake --build /build/mqas --target test_p2p_ser test_relay_ser --parallel 2 && \
    mkdir -p /opt/app/bin /opt/app/lib && \
    cp /build/mqas/examples/test_p2p_ser/test_p2p_ser /build/mqas/examples/test_relay_ser/test_relay_ser /opt/app/bin/ && \
    find /build/mqas /opt/boringssl/lib -type f -name '*.so*' -exec cp -Lf {} /opt/app/lib/ \;

FROM ${BASE_IMAGE}
ENV DEBIAN_FRONTEND=noninteractive
RUN rm -f /etc/apt/sources.list.d/* && \
    printf 'deb http://mirrors.aliyun.com/debian trixie main\ndeb http://mirrors.aliyun.com/debian-security trixie-security main\n' > /etc/apt/sources.list && \
    apt-get update && apt-get install -y --no-install-recommends libuv1 libsigc++-3.0-0 zlib1g ca-certificates && \
    rm -rf /var/lib/apt/lists/*
COPY --from=build /opt/app /opt/app
ENV LD_LIBRARY_PATH=/opt/app/lib
WORKDIR /data
EXPOSE 8084/udp 8085/udp
ENTRYPOINT ["/opt/app/bin/test_p2p_ser"]


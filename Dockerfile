FROM ubuntu:24.04 AS build

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential ca-certificates cmake git libjsoncpp-dev libpq-dev libssl-dev ninja-build uuid-dev zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*

RUN git clone --depth 1 --branch v1.9.14 --recurse-submodules --shallow-submodules \
    https://github.com/drogonframework/drogon.git /tmp/drogon \
    && cmake -S /tmp/drogon -B /tmp/drogon-build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DBUILD_EXAMPLES=OFF -DBUILD_CTL=OFF \
        -DBUILD_MYSQL=OFF -DBUILD_SQLITE=OFF -DBUILD_REDIS=OFF -DBUILD_BROTLI=OFF -DBUILD_YAML_CONFIG=OFF \
    && cmake --build /tmp/drogon-build --parallel 2 \
    && cmake --install /tmp/drogon-build

WORKDIR /src
COPY . .
RUN cmake -S . -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    && cmake --build /build --parallel 2 \
    && ctest --test-dir /build --output-on-failure

FROM ubuntu:24.04 AS runtime

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates libjsoncpp25 libpq5 libssl3t64 libuuid1 zlib1g \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /app
RUN install -d -o 10001 -g 10001 uploads
COPY --from=build /build/store-catalog-service ./store-catalog-service
USER 10001
ENV STORE_CATALOG_HOST=0.0.0.0
EXPOSE 8086
CMD ["/app/store-catalog-service"]

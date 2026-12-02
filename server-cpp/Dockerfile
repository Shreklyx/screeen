FROM debian:trixie-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends cmake g++ make libboost-dev libicu-dev && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY native/core native/core
COPY server-cpp server-cpp
RUN cmake -S server-cpp -B /build -DCMAKE_BUILD_TYPE=Release && cmake --build /build -j2

FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends libicu76 curl && rm -rf /var/lib/apt/lists/* && install -d -o 65532 -g 65532 -m 0700 /data
WORKDIR /app
COPY --from=build /build/screeen-server /usr/local/bin/
COPY --chmod=u=rwX,go=rX public public
ENV HOST=0.0.0.0 PORT=8080 DATA_DIR=/data
USER 65532:65532
HEALTHCHECK --interval=10s --timeout=2s CMD curl --fail --silent http://127.0.0.1:8080/readyz >/dev/null
ENTRYPOINT ["/usr/local/bin/screeen-server"]

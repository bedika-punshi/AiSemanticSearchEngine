# syntax=docker/dockerfile:1
# Backend image: build stage compiles search_engine against Ubuntu packages plus the
# pinned ONNX Runtime / PDFium releases that CMake downloads and verifies; the runtime
# stage contains only the binary, the shared libraries it links, the model, the SQL
# migrations and a sample corpus.

FROM ubuntu:24.04 AS build
ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake ca-certificates curl python3 \
        libpq-dev libopenblas-dev liblapack-dev libzip-dev zipcmp zipmerge ziptool libpugixml-dev libicu-dev \
        nlohmann-json3-dev libssl-dev libasio-dev \
    && rm -rf /var/lib/apt/lists/*

# FAISS is not packaged for Ubuntu 24.04: build the pinned release (cached layer).
COPY scripts/build_faiss.sh /tmp/build_faiss.sh
RUN /tmp/build_faiss.sh /usr/local

WORKDIR /src
COPY CMakeLists.txt ./
COPY cmake cmake
COPY include include
COPY src src
COPY tools tools
COPY tests tests
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSSE_BUILD_TESTS=OFF \
    && cmake --build build -j"$(nproc)" --target search_engine

# Collect every shared library the binary needs except the C runtime itself.
RUN mkdir -p /out/lib \
    && ldd build/search_engine | awk '/=> \// {print $3}' \
       | grep -vE '/(libc|libm|libdl|librt|libpthread|ld-linux[^/]*)\.so' \
       | xargs -I{} cp -L {} /out/lib/ \
    && cp build/search_engine /out/

COPY scripts scripts
RUN scripts/download_model.sh /out/models
# Sample corpus for the demo: 600 ArguAna arguments (CC BY 4.0) + labelled queries.
RUN python3 scripts/fetch_eval_corpus.py --sample 600 --cache /tmp/dl \
        --corpus /out/data/documents/arguana --eval /out/data/eval

FROM ubuntu:24.04
ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates curl \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --create-home --home-dir /app sse
WORKDIR /app
COPY --from=build /out/lib /opt/sse/lib
COPY --from=build /out/search_engine /usr/local/bin/search_engine
COPY --from=build /out/models models
COPY --from=build /out/data data
COPY sql sql
RUN mkdir -p data/index && chown -R sse:sse /app
ENV LD_LIBRARY_PATH=/opt/sse/lib \
    SSE_HOME=/app \
    DOCUMENTS_DIR=data/documents \
    INDEX_DIR=data/index \
    API_PORT=8080
USER sse
EXPOSE 8080
HEALTHCHECK --interval=10s --timeout=3s --start-period=30s --retries=5 \
    CMD curl -fsS http://localhost:8080/health || exit 1
ENTRYPOINT ["search_engine"]
CMD ["serve"]

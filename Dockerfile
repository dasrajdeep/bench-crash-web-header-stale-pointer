FROM ubuntu:24.04

RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        build-essential cmake gdb netcat-openbsd file \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . .
RUN sed -i 's/\r$//' tools/generate_core.sh tools/generate_core.gdb \
    && chmod +x tools/generate_core.sh

RUN cmake -S . -B /build -G "Unix Makefiles" \
        -DWEBSCANREPRO_ENABLE_ASAN=ON \
    && cmake --build /build --parallel 4

CMD ["ctest", "--test-dir", "/build", "--output-on-failure"]

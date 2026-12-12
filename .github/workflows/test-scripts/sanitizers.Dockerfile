FROM ubuntu:26.04

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -qq \
    && apt-get install -y --no-install-recommends \
       gcc-15 g++-15 cmake ninja-build flex bison \
       git python3 ca-certificates \
    && update-alternatives --install /usr/bin/gcc gcc /usr/bin/gcc-15 100 \
    && update-alternatives --install /usr/bin/g++ g++ /usr/bin/g++-15 100 \
    && rm -rf /var/lib/apt/lists/*

COPY .github/workflows/test-scripts/run-sanitizers.sh /usr/local/bin/run-sanitizers.sh
ENTRYPOINT ["/bin/bash", "/usr/local/bin/run-sanitizers.sh"]

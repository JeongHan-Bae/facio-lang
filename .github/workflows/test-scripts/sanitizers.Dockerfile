FROM ubuntu:26.04

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -qq \
    && apt-get install -y --no-install-recommends \
       g++-15 cmake ninja-build flex bison \
       git python3 ca-certificates \
    && rm -rf /var/lib/apt/lists/*

COPY .github/workflows/test-scripts/run-sanitizers.sh /usr/local/bin/run-sanitizers.sh
ENTRYPOINT ["/bin/bash", "/usr/local/bin/run-sanitizers.sh"]

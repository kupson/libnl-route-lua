FROM debian:bookworm-slim

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update \
	&& apt-get install -y --no-install-recommends \
		build-essential \
		iproute2 \
		liblua5.1-0-dev \
		libnl-3-dev \
		libnl-route-3-dev \
		lua-busted \
		lua5.1 \
		make \
		pkg-config \
	&& rm -rf /var/lib/apt/lists/*

WORKDIR /work

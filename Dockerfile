# Dedicated server in a scratch image: static Linux binary plus the client payload it serves.
# Config and player profiles live in /data (mount a volume there).
FROM debian:stable-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends g++ g++-mingw-w64-i686 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY src ./src
RUN g++ -O2 -s -static -std=c++17 -Isrc src/server/main.cpp -o GrandCoopIV.Server
RUN i686-w64-mingw32-g++ -shared -O2 -s -ffunction-sections -fdata-sections -Wl,--gc-sections -std=c++17 \
      -DGCIV_PAYLOAD_DLL -static -static-libgcc -static-libstdc++ -Isrc \
      src/client/payload_main.cpp -o GrandCoopIV.Client.dll -lws2_32 -luser32

FROM scratch
COPY --from=build /src/GrandCoopIV.Server /app/GrandCoopIV.Server
COPY --from=build /src/GrandCoopIV.Client.dll /app/GrandCoopIV.Client.dll
WORKDIR /data
EXPOSE 4498/udp
ENTRYPOINT ["/app/GrandCoopIV.Server"]

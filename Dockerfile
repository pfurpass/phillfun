# ---- Build ----------------------------------------------------------------
FROM alpine:3.20 AS build
RUN apk add --no-cache build-base cmake openssl-dev linux-headers
WORKDIR /src
COPY CMakeLists.txt ./
COPY src ./src
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j"$(nproc)"

# ---- Laufzeit -------------------------------------------------------------
FROM alpine:3.20
RUN apk add --no-cache libstdc++ libcrypto3 \
 && adduser -D -H -u 10001 aether \
 && mkdir -p /data && chown aether /data
WORKDIR /app
COPY --from=build /src/build/aether-core /app/aether-core
COPY web /app/web
USER aether
ENV AETHER_HOST=127.0.0.1 AETHER_PORT=5100 AETHER_WEB=/app/web AETHER_DATA=/data
EXPOSE 5100
CMD ["/app/aether-core"]

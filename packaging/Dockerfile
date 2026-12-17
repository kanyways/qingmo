# QingMo Linux 构建镜像（debian:buster = glibc 2.28，与宿主 Deepin 20.9 兼容）
# 多阶段：build 编译/测试/打包，交付层只保留便携目录 + deb + tar.gz
FROM debian:buster AS build

ENV DEBIAN_FRONTEND=noninteractive

# buster 已 EOL：优先阿里云 archive 镜像，失败回退 archive.debian.org
# 基底镜像自带 libc6/zlib1g 已到 u3/u2，buster main 归档只有 u1，必须同时挂 updates/security 归档
RUN printf 'deb http://mirrors.aliyun.com/debian-archive/debian buster main\ndeb http://mirrors.aliyun.com/debian-archive/debian buster-updates main\ndeb http://mirrors.aliyun.com/debian-archive/debian-security buster/updates main\n' > /etc/apt/sources.list && \
    { apt-get -o Acquire::Check-Valid-Until=false -o Acquire::http::Timeout=20 -o Acquire::Retries=1 update \
      || { echo '>>> 阿里云镜像不可用，回退 archive.debian.org'; \
           printf 'deb http://archive.debian.org/debian buster main\ndeb http://archive.debian.org/debian buster-updates main\ndeb http://archive.debian.org/debian-security buster/updates main\n' > /etc/apt/sources.list; \
           apt-get -o Acquire::Check-Valid-Until=false update; }; } && \
    apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config patchelf dpkg-dev file p7zip-full ca-certificates \
      libgl1-mesa-dev libx11-dev libxkbcommon-dev libfontconfig1-dev libfreetype6-dev libdbus-1-dev && \
    rm -rf /var/lib/apt/lists/*

# Qt 5.15.2 官方二进制（CentOS 7 构建，glibc 2.17 上限）+ 内置 ICU
COPY qtbase.7z /tmp/qt/qtbase.7z
COPY icu.7z /tmp/qt/icu.7z
RUN mkdir -p /opt/qt && 7z x -y -o/opt/qt /tmp/qt/qtbase.7z > /dev/null && \
    7z x -y -o/opt/qt /tmp/qt/icu.7z > /dev/null && rm -rf /tmp/qt && \
    ls /opt/qt/5.15.2/gcc_64/lib/libQt5Widgets.so.5

# 源码
COPY CMakeLists.txt LICENSE README.md THIRD_PARTY_NOTICES.md /src/
COPY src/ /src/src/
COPY third_party/ /src/third_party/
COPY tests/ /src/tests/
COPY examples/ /src/examples/
COPY packaging/ /src/packaging/

# 编译 + 单元测试（容器内不依赖 X）
RUN cmake -S /src -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/opt/qt/5.15.2/gcc_64 \
      -DQINGMO_BUILD_TESTS=ON -DQINGMO_BUILD_BENCH=OFF && \
    cmake --build /build && \
    /build/test_core && /build/test_stores && /build/test_filewatch && /build/test_system

# 组装便携目录（Qt 依赖库 + 插件 + qt.conf + 冒烟测试）
RUN bash /src/packaging/bundle_linux.sh /build /opt/qt/5.15.2/gcc_64 \
      /opt/portable/qingmo-linux-x64 /src/examples/welcome.md

# 组装标准 /usr 布局 deb（/usr/bin/qingmo + /usr/lib/qingmo + /usr/share）
ARG APPID=com.qingmo.editor
ARG VERSION=0.1.0
ARG DEB_VERSION=0.1.0-1
RUN APPID=$APPID VERSION=$VERSION DEB_VERSION=$DEB_VERSION \
      bash /src/packaging/make_deb.sh /opt/portable/qingmo-linux-x64 /tmp/qingmo.deb /src/packaging

RUN cd /opt/portable && tar -czf /tmp/qingmo-linux-x64.tar.gz qingmo-linux-x64

# 交付层：仅产物
FROM debian:buster
COPY --from=build /opt/portable/qingmo-linux-x64 /opt/bundle
COPY --from=build /tmp/qingmo.deb /tmp/qingmo.deb
COPY --from=build /tmp/qingmo-linux-x64.tar.gz /tmp/qingmo-linux-x64.tar.gz

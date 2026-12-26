FROM ubuntu:24.04
RUN apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends linux-tools-generic hwdata python3-usb usbutils kmod curl >/dev/null && ln -sf $(ls -d /usr/lib/linux-tools/*/usbip | head -1) /usr/local/bin/usbip

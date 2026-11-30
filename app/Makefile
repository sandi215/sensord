# Build sensord + sensorctl for QNX 8.0 (x86_64).
# Requires the SDP environment:  source ~/qnx800/sdp800/qnxsdp-env.sh
# Usage:  make          (builds both)
#         make clean    (removes binaries)

QCC    ?= qcc
CFLAGS ?= -Vgcc_ntox86_64

all: sensord sensorctl

sensord: sensord.c
	$(QCC) $(CFLAGS) -o $@ $< -lm

sensorctl: sensorctl.c
	$(QCC) $(CFLAGS) -o $@ $<

clean:
	rm -f sensord sensorctl

.PHONY: all clean

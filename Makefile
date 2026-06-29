.PHONY: all scanner advertiser scan_and_advertise blue_nc

all: scanner advertiser scan_and_advertise blue_nc

scanner: scanner.c
	gcc scanner.c -o ./build/scanner
advertiser: post_adver.c
	gcc post_adver.c -o ./build/post_adver
scan_and_advertise: scan_and_advertise.c
	gcc scan_and_advertise.c -o ./build/scan_and_adver
blue_nc: blue_nc.c connection_handler.c bluetooth_utils.c | build
	gcc -Wall blue_nc.c connection_handler.c bluetooth_utils.c -lbluetooth -o ./build/blue_nc
build:
	mkdir -p build
clean:
	rm -rf ./build/*

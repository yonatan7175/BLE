#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "bluetooth_utils.h"



struct packet { 
    u_char mac_addr[6];
    u_char payload[31];
    u_char payload_len;
};

int initiate_connection();

void send_packet(int socket, char* packet, unsigned char packet_len);
/*
read packet - with checksum attention
*/
size_t read_packets(int socket, struct packet* buffer, size_t max_possible_count);
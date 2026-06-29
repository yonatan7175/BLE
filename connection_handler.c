#include <stdio.h>
#include <stdlib.h>
#include "connection_handler.h"


unsigned char buff_modulu_calc(unsigned char* buff, size_t buff_len) {
    unsigned char modulu = 0;
    for(size_t i = 0; i < buff_len; i++) {
        modulu += buff[i];
    }
    return (modulu % 256);
}



int initiate_connection() {
    return initiate_socket();
}

void send_packet(int socket, char* packet, unsigned char packet_len) {
    char payload[32];
    /* on the wire we prepend a 1-byte checksum, so the payload itself is
       capped at 30 bytes to keep the total within the 31-byte adv-data limit */
    if(packet_len > 30) {
        perror("send_packet - max packet len is 30\n");
        return;
    }
    //compute modulu 256 of the packet
    unsigned char checksum = buff_modulu_calc((unsigned char*)packet, packet_len);
    payload[0] = checksum;
    memcpy(&payload[1], packet, packet_len);
    le_set_adv_data(socket, payload, packet_len + 1);
}

/*
read packet - with checksum attention
*/
size_t read_packets(int socket, struct packet* buffer, size_t max_possible_count) {
    /* read_data writes records as [addr(6)][len(1)][data(len)]; each data
       block is at most a full struct packet's worth of bytes, so size the
       raw scratch buffer by packet count. */
    size_t raw_capacity = max_possible_count * sizeof(struct packet);
    char* raw_data_buffer = (char *)malloc(raw_capacity);
    if (!raw_data_buffer) {
        perror("read packets - malloc failed\n");
        return 0;
    }

    //lets do the regular read
    ssize_t r = read_data(socket, raw_data_buffer, raw_capacity);
    if(r < 0) {
        perror("read packets - failed in read data\n");
        free(raw_data_buffer);
        return 0;
    }

    /* parse the concatenated [addr(6)][len(1)][data(len)] records.  Each data
       block is [checksum(1)][payload], so verify the checksum and strip it. */
    uint8_t *p     = (uint8_t *)raw_data_buffer;
    uint8_t *end   = (uint8_t *)raw_data_buffer + r;
    size_t   count = 0;

    while (count < max_possible_count && p + 7 <= end) {
        uint8_t *addr     = p;  p += 6;
        uint8_t  data_len = *p++;
        if (p + data_len > end) break;          /* truncated record         */
        uint8_t *data     = p;  p += data_len;

        if (data_len < 1) continue;             /* no room for checksum byte */

        uint8_t  checksum    = data[0];
        uint8_t *payload     = data + 1;
        uint8_t  payload_len = data_len - 1;

        /* never trust the controller's length past our fixed payload field  */
        if (payload_len > sizeof(buffer[count].payload))
            continue;

        if (buff_modulu_calc(payload, payload_len) != checksum)
            continue;                           /* corrupt - drop it         */

        memcpy(buffer[count].mac_addr, addr, 6);
        memcpy(buffer[count].payload, payload, payload_len);
        buffer[count].payload_len = payload_len;
        count++;
    }

    free(raw_data_buffer);
    return count;
}
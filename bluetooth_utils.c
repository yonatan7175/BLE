#include "bluetooth_utils.h"

static volatile int running = 1;

static void on_signal(int sig) { (void)sig; running = 0; }

static void send_cmd(int sock, uint16_t opcode,
                     const uint8_t *params, uint8_t plen)
{
    uint8_t buf[HCI_BUF];
    buf[0] = H4_CMD_PKT;
    buf[1] = opcode & 0xFF;
    buf[2] = (opcode >> 8) & 0xFF;
    buf[3] = plen;
    if (plen) memcpy(buf + 4, params, plen);
    if (write(sock, buf, 4 + plen) < 0) {
        perror("write HCI cmd");
        exit(1);
    }
}

static uint8_t wait_cmd_complete(int sock, uint16_t opcode)
{
    uint8_t buf[HCI_BUF];
    for (;;) {
        ssize_t n = read(sock, buf, sizeof(buf));
        if (n < 0) { perror("read"); exit(1); }
        if (buf[0] != H4_EVT_PKT)      continue;
        if (buf[1] != EVT_CMD_COMPLETE) continue;
        if (n < 7)                      continue;
        uint16_t op = (uint16_t)buf[4] | ((uint16_t)buf[5] << 8);
        if (op != opcode)               continue;
        return buf[6];   /* status byte */
    }
}

static void hci_reset(int sock)
{
    send_cmd(sock, OP_RESET, NULL, 0);
    uint8_t s = wait_cmd_complete(sock, OP_RESET);
    if (s) { fprintf(stderr, "[scan] HCI Reset failed: 0x%02X\n", s); exit(1); }
    printf("[scan] HCI Reset: OK\n");
}


static void set_event_mask(int sock)
{
    uint8_t mask[8] = {
        0xFF, 0xFF, 0xFB, 0xFF, 0x07, 0xF8, 0xBF, 0x3D
    };
    send_cmd(sock, OP_SET_EVENT_MASK, mask, sizeof(mask));
    uint8_t s = wait_cmd_complete(sock, OP_SET_EVENT_MASK);
    if (s) { fprintf(stderr, "[scan] Set Event Mask failed: 0x%02X\n", s); exit(1); }
    printf("[scan] Set Event Mask (LE Meta enabled): OK\n");
}

static void le_set_event_mask(int sock)
{
    uint8_t mask[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    send_cmd(sock, OP_LE_SET_EVENT_MASK, mask, sizeof(mask));
    uint8_t s = wait_cmd_complete(sock, OP_LE_SET_EVENT_MASK);
    if (s) { fprintf(stderr, "[scan] LE Set Event Mask failed: 0x%02X\n", s); exit(1); }
    printf("[scan] LE Set Event Mask: OK\n");
}


static void le_set_scan_params(int sock)
{
    uint8_t params[7];
    params[0] = SCAN_TYPE;
    params[1] = SCAN_INTERVAL & 0xFF;
    params[2] = SCAN_INTERVAL >> 8;
    params[3] = SCAN_WINDOW & 0xFF;
    params[4] = SCAN_WINDOW >> 8;
    params[5] = 0x00;                  /* own address: public               */
    params[6] = 0x00;                  /* filter policy: accept all         */

    send_cmd(sock, OP_LE_SET_SCAN_PARAM, params, sizeof(params));
    uint8_t s = wait_cmd_complete(sock, OP_LE_SET_SCAN_PARAM);
    if (s) {
        fprintf(stderr, "[scan] LE Set Scan Params failed: 0x%02X\n", s);
        exit(1);
    }
    printf("[scan] LE Set Scan Parameters: OK\n");
}


static void le_set_scan_enable(int sock, uint8_t enable)
{
    uint8_t params[2] = { enable, 0x00 };   /* show all, incl. duplicates   */
    send_cmd(sock, OP_LE_SET_SCAN_ENABLE, params, sizeof(params));
    uint8_t s = wait_cmd_complete(sock, OP_LE_SET_SCAN_ENABLE);
    if (s) {
        fprintf(stderr, "[scan] LE Set Scan Enable failed: 0x%02X\n", s);
        exit(1);
    }
    printf("[scan] LE Set Scan Enable (%s): OK\n", enable ? "start" : "stop");
}

static void le_set_adv_params(int sock)
{
    uint8_t params[15];
    memset(params, 0, sizeof(params));

    params[0]  = ADV_INTERVAL & 0xFF;     /* min_interval LSB               */
    params[1]  = ADV_INTERVAL >> 8;       /* min_interval MSB               */
    params[2]  = ADV_INTERVAL & 0xFF;     /* max_interval LSB               */
    params[3]  = ADV_INTERVAL >> 8;       /* max_interval MSB               */
    params[4]  = 0x03;                    /* ADV_NONCONN_IND (non-connect.) */
	//this byte can be managed and used for data(this just like source MAC!!!)
    params[5]  = 0x00;                    /* own addr type: public           */
    params[6]  = 0x00;                    /* peer addr type                  */
    /* params[7..12] = peer addr, all zero (not used for NONCONN)            */
    params[13] = 0x07;                    /* all 3 advertising channels      */
    params[14] = 0x00;                    /* filter policy: allow all        */

    send_cmd(sock, OP_LE_SET_ADV_PARAM, params, sizeof(params));

    uint8_t status = wait_cmd_complete(sock, OP_LE_SET_ADV_PARAM);
    if (status != 0) {
        fprintf(stderr, "[adv] LE Set Adv Params failed: 0x%02X\n", status);
        exit(1);
    }
    printf("[adv] LE Set Advertising Parameters: OK\n");
}


void le_set_adv_data(int sock, char* advertising_data, unsigned char adver_data_len)
{
    if(adver_data_len > 31) {
        perror("le_set_adv_data - asked to send to much data\n");
        return;
    }
    /* 32-byte command parameter block: [total_len] + [31 bytes AD data]     */
    uint8_t params[32];
    params[0] = adver_data_len;
    memcpy(&params[1], advertising_data, adver_data_len);
    send_cmd(sock, OP_LE_SET_ADV_DATA, params, sizeof(params));

    uint8_t status = wait_cmd_complete(sock, OP_LE_SET_ADV_DATA);
    if (status != 0) {
        fprintf(stderr, "[adv] LE Set Adv Data failed: 0x%02X\n", status);
        exit(1);
    }
    printf("[adv] LE Set Advertising Data: OK  (AD bytes: %u)\n", params[0]);
}


static void le_set_adv_enable(int sock, uint8_t enable)
{
    send_cmd(sock, OP_LE_SET_ADV_ENABLE, &enable, 1);

    uint8_t status = wait_cmd_complete(sock, OP_LE_SET_ADV_ENABLE);
    if (status != 0) {
        fprintf(stderr, "[adv] LE Set Advertise Enable failed: 0x%02X\n", status);
        exit(1);
    }
    printf("[adv] LE Set Advertise Enable (%s): OK\n",
           enable ? "start" : "stop");
}

/*reads data from the socket and returns it to the inp_buffer
this is just concatenated packets. 

packet size:(in here we dont care about the size)
*/
size_t read_data(int sock, char* inp_buff, size_t max_count) {

    //printf("trying to read scans\n\n");
    char* inp_buffer_pointer = inp_buff;
    char* raw_buff = malloc(2 * max_count);
    if (!raw_buff) {
        perror("read_data - malloc failed\n");
        return (size_t)-1;
    }

    ssize_t n = read(sock, raw_buff, 2 * max_count);
    if (n < 0) {
        perror("read failed\n");
        free(raw_buff);
        return (size_t)-1;
    }

    /* only care about LE Meta Events / advertising reports.  Anything else
       (command-complete, etc.) is not an error - just "no packets".         */
    if (n < 5 ||
        (uint8_t)raw_buff[0] != H4_EVT_PKT ||
        (uint8_t)raw_buff[1] != EVT_LE_META ||
        (uint8_t)raw_buff[3] != LE_ADV_REPORT) {
        free(raw_buff);
        return 0;
    }

    uint8_t  num_reports = (uint8_t)raw_buff[4];
    uint8_t *p           = (uint8_t *)&raw_buff[5];
    uint8_t *end         = (uint8_t *)raw_buff + n;

    for (int i = 0; i < num_reports; i++) {
        /* fixed header per report: evt_type(1) addr_type(1) addr(6) len(1) */
        if (p + 9 > end) break;
        p++;                                 /* evt_type   */
        p++;                                 /* addr_type  */
        uint8_t *addr     = p;  p += 6;
        uint8_t  data_len = *p++;
        if (p + data_len + 1 > end) break;   /* data + rssi truncated      */
        uint8_t *data     = p;  p += data_len;
        p++;                                 /* rssi (unused here)         */

        /* never write past the caller's buffer                            */
        if ((size_t)(inp_buffer_pointer - inp_buff) + 7 + data_len > max_count) {
            perror("read_data - inp_buff full, dropping reports\n");
            break;
        }

        memcpy(inp_buffer_pointer, addr, 6);
        inp_buffer_pointer += 6;
        memcpy(inp_buffer_pointer, &data_len, 1);
        inp_buffer_pointer += 1;
        memcpy(inp_buffer_pointer, data, data_len);
        inp_buffer_pointer += data_len;
    }

    free(raw_buff);
    return (size_t)(inp_buffer_pointer - inp_buff);
}



static void make_socket_maxed_sized(int sock) {

    int max;
    FILE *f = fopen("/proc/sys/net/core/rmem_max", "r");
    fscanf(f, "%d", &max);
    fclose(f);
    // apply it to your socket
    setsockopt(sock, SOL_SOCKET, SO_RCVBUF, &max, sizeof(max));
    return;
}

int initiate_socket(void) { 

    /* to stop the scan loop gracefully on relevant signal */
    struct sigaction sa = { 0 };
    sa.sa_handler = on_signal;
    sigaction(SIGINT,  &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    printf("[scan] taking exclusive control of hci%d\n", HCI_DEV_ID);

    /* 1. bring the adapter DOWN so HCI_CHANNEL_USER bind succeeds           */
    int ctl = socket(AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI);
    if (ctl < 0) { perror("socket (ctl)"); return -1; }
    if (ioctl(ctl, HCIDEVDOWN, HCI_DEV_ID) < 0) {
        perror("ioctl HCIDEVDOWN");
        close(ctl);
        return -1;
    }
    close(ctl);

    /* 2. open the working socket                                             */
    int sock = socket(AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI);
    if (sock < 0) { perror("socket"); return -1; }
    make_socket_maxed_sized(sock);

    struct sockaddr_hci hci_addr = {
        .hci_family  = AF_BLUETOOTH,
        .hci_dev     = HCI_DEV_ID,
        .hci_channel = HCI_CHANNEL_USER,
    };
    if (bind(sock, (struct sockaddr *)&hci_addr, sizeof(hci_addr)) < 0) {
        perror("bind (HCI_CHANNEL_USER)");
        close(sock);
        return -1;
    }
    hci_reset(sock);
    /*start advertising - and than scan*/
    le_set_adv_params(sock);
    char* def = "pro";
    le_set_adv_data(sock, def, 4);
    le_set_adv_enable(sock, 0x01);
    /*initiates the scanning*/
    printf("[adv] broadcasting  company=0x%04X  payload=", COMPANY_ID);
    for (size_t i = 0; i < PAYLOAD_LEN; i++)
        printf("%02X", PAYLOAD[i]);
    printf("\nNow starting to scan!\n");
    set_event_mask(sock);
    le_set_event_mask(sock);
    le_set_scan_params(sock);
    le_set_scan_enable(sock, 0x01);

    return sock;

}
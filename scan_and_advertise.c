#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <bluetooth/bluetooth.h>
#include <bluetooth/hci.h>

#define HCI_DEV_ID 0

//passive scan
#define SCAN_TYPE       0x00

#define SCAN_INTERVAL   0x0010   /* 0x0010 × 0.625 ms = 10 ms               */
#define SCAN_WINDOW     0x0010   /* same as interval                         */

//HCI opcodes
#define OP_RESET               0x0C03
#define OP_SET_EVENT_MASK      0x0C01
#define OP_LE_SET_EVENT_MASK   0x2001
#define OP_LE_SET_SCAN_PARAM   0x200B
#define OP_LE_SET_SCAN_ENABLE  0x200C
#define OP_LE_SET_ADV_PARAM      0x2006  
#define OP_LE_SET_ADV_DATA       0x2008
#define OP_LE_SET_ADV_ENABLE     0x200A


/* ---- packet / event types ------------------------------------------------*/
#define H4_CMD_PKT             0x01
#define H4_EVT_PKT             0x04
#define EVT_CMD_COMPLETE       0x0E
#define EVT_LE_META            0x3E
#define LE_ADV_REPORT          0x02  /* subevent code inside LE Meta          */

/* ---- AD types (BT GAP spec) ----------------------------------------------*/
#define AD_FLAGS               0x01
#define AD_NAME_SHORT          0x08
#define AD_NAME_COMPLETE       0x09
#define AD_TX_POWER            0x0A
#define AD_SERVICE_UUID16      0x02  /* incomplete list                       */
#define AD_SERVICE_UUID16_COMP 0x03  /* complete list                         */
#define AD_MANUFACTURER        0xFF

/*advertisment data*/
#define COMPANY_ID      0xACDC
#define ADV_INTERVAL    0x0640
static const uint8_t PAYLOAD[]  = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0xA };
#define PAYLOAD_LEN     ((uint8_t)sizeof(PAYLOAD))
static const char LOCAL_NAME[] = "ARAZONETPROMAX";
#define LOCAL_NAME_LEN  ((uint8_t)(sizeof(LOCAL_NAME) - 1))  /* drop the '\0' */
#define HCI_BUF                260


/* set to 0 by SIGINT/SIGTERM to exit scan_loop cleanly*/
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

/* --------------------------------------------------------------------------
 * set_event_mask — HCI_Set_Event_Mask (0x0C01)
 *
 * Bluetooth Core Spec Vol 4, Part E, Section 7.3.1
 * After HCI_Reset the controller's default Event Mask is
 * 0x00001FFFFFFFFFFF, which has the *LE Meta Event* (bit 61) DISABLED.
 * On a raw HCI_CHANNEL_USER socket nothing sets this up for us, so unless we
 * enable bit 61 here the controller never reports LE Advertising Reports
 * (0x3E) and scan_loop blocks forever with zero output.
 *
 * We send the well-known mask 0x3DBFF807FFFBFFFF (bit 61 set), which is the
 * value the Linux HCI core uses; it covers LE Meta plus the standard events.
 * Octet 0 = LSB on the wire.
 * --------------------------------------------------------------------------*/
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

/* --------------------------------------------------------------------------
 * le_set_event_mask — HCI_LE_Set_Event_Mask (0x2001)
 *
 * Bluetooth Core Spec Vol 4, Part E, Section 7.8.1
 * The LE Advertising Report sub-event is enabled by default, but we set the
 * full mask explicitly so the controller state does not depend on defaults.
 * --------------------------------------------------------------------------*/
static void le_set_event_mask(int sock)
{
    uint8_t mask[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    send_cmd(sock, OP_LE_SET_EVENT_MASK, mask, sizeof(mask));
    uint8_t s = wait_cmd_complete(sock, OP_LE_SET_EVENT_MASK);
    if (s) { fprintf(stderr, "[scan] LE Set Event Mask failed: 0x%02X\n", s); exit(1); }
    printf("[scan] LE Set Event Mask: OK\n");
}

/* --------------------------------------------------------------------------
 * le_set_scan_params — HCI_LE_Set_Scan_Parameters (0x200B)
 *
 * Bluetooth Core Spec Vol 4, Part E, Section 7.8.10
 * Parameters (7 bytes):
 *   LE_Scan_Type           1 byte  0x00=passive 0x01=active
 *   LE_Scan_Interval       2 bytes LE  (N × 0.625 ms)
 *   LE_Scan_Window         2 bytes LE  (N × 0.625 ms, must be ≤ Interval)
 *   Own_Address_Type       1 byte  0x00=public 0x01=random
 *   Scanning_Filter_Policy 1 byte  0x00=accept all advertisers
 *
 * ⚠ Cannot be changed while scanning is enabled.
 * --------------------------------------------------------------------------*/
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

/* --------------------------------------------------------------------------
 * le_set_scan_enable — HCI_LE_Set_Scan_Enable (0x200C)
 *
 * Bluetooth Core Spec Vol 4, Part E, Section 7.8.11
 * Parameters (2 bytes):
 *   LE_Scan_Enable      0x01=enable  0x00=disable
 *   Filter_Duplicates   0x00=report all  0x01=suppress same address
 * --------------------------------------------------------------------------*/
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

/* --------------------------------------------------------------------------
 * evt_type_str — advertising PDU type as a readable string
 * --------------------------------------------------------------------------*/
static const char *evt_type_str(uint8_t t)
{
    switch (t) {
        case 0x00: return "ADV_IND";           /* connectable undirected     */
        case 0x01: return "ADV_DIRECT_IND";    /* connectable directed       */
        case 0x02: return "ADV_SCAN_IND";      /* scannable undirected       */
        case 0x03: return "ADV_NONCONN_IND";   /* non-connectable (beacon)   */
        case 0x04: return "SCAN_RSP";          /* scan response              */
        default:   return "unknown";
    }
}

/* --------------------------------------------------------------------------
 * parse_ad — decode and print AD structures from advertising data
 *
 * Each AD structure (BT GAP spec):
 *   [length] [type] [value × (length-1)]
 *   length counts the type byte but NOT itself.
 *
 * Example — Manufacturer Specific:
 *   [0x07] [0xFF] [company_id LSB] [company_id MSB] [payload × 4]
 * --------------------------------------------------------------------------*/
static void parse_ad(const uint8_t *data, uint8_t data_len)
{
    const uint8_t *p   = data;
    const uint8_t *end = data + data_len;

    while (p < end) {
        uint8_t ad_len = *p++;
        if (ad_len == 0 || p + ad_len > end) break;   /* malformed / padding */

        uint8_t        ad_type = *p++;
        const uint8_t *val     = p;
        uint8_t        val_len = ad_len - 1;           /* excludes type byte  */

        switch (ad_type) {

        case AD_FLAGS:
            printf("    flags      : 0x%02X", val[0]);
            if (val[0] & 0x01) printf(" LE-limited");
            if (val[0] & 0x02) printf(" LE-general");
            if (val[0] & 0x04) printf(" no-BR/EDR");
            printf("\n");
            break;

        case AD_NAME_SHORT:
        case AD_NAME_COMPLETE:
            printf("    name       : %.*s\n", val_len, (const char *)val);
            break;

        case AD_TX_POWER:
            printf("    tx power   : %d dBm\n", (int8_t)val[0]);
            break;

        case AD_SERVICE_UUID16:
        case AD_SERVICE_UUID16_COMP:
            printf("    svc uuid16 :");
            for (uint8_t i = 0; i + 1 < val_len; i += 2)
                printf(" 0x%04X", (uint16_t)val[i] | ((uint16_t)val[i+1] << 8));
            printf("\n");
            break;

        case AD_MANUFACTURER:
            if (val_len >= 2) {
                uint16_t company = (uint16_t)val[0] | ((uint16_t)val[1] << 8);
                printf("    mfr data   : company=0x%04X  payload=", company);
                for (uint8_t i = 2; i < val_len; i++)
                    printf("%02X ", val[i]);
                printf("\n");
            }
            break;

        default:
            printf("    AD[0x%02X]   : ", ad_type);
            for (uint8_t i = 0; i < val_len; i++)
                printf("%02X ", val[i]);
            printf("\n");
            break;
        }

        p = val + val_len;
    }
}

/* --------------------------------------------------------------------------
 * scan_loop — read LE Advertising Report events until Ctrl+C
 *
 * LE Meta Event (0x3E) layout in the H4 buffer:
 *
 *   buf[0] = 0x04                H4 event type
 *   buf[1] = 0x3E                LE Meta Event code
 *   buf[2] = plen
 *   buf[3] = 0x02                subevent: LE Advertising Report
 *   buf[4] = num_reports         usually 1
 *
 *   walked with pointer p, per report:
 *     *p++        event_type    (1 byte)
 *     *p++        addr_type     0x00=public  0x01=random
 *     p[0..5]     bdaddr        6 bytes, little-endian
 *                               → print as [5]..[0] for big-endian display
 *     *p++        data_len      (1 byte)
 *     p[0..N-1]   data          AD structures (N = data_len bytes)
 *     *p++        rssi          int8_t signed dBm
 * --------------------------------------------------------------------------*/
static void scan_loop(int sock)
{
    uint8_t buf[HCI_BUF];
    printf("[scan] listening for BLE advertisements... Ctrl+C to stop\n\n");

    while (running) {
        ssize_t n = read(sock, buf, sizeof(buf));
        if (n < 0) {
            if (!running) break;   /* SIGINT woke up the blocking read */
            perror("read");
            break;
        }

        /* only care about LE Meta Events / advertising reports              */
        if (buf[0] != H4_EVT_PKT)            continue;
        if (buf[1] != EVT_LE_META)            continue;
        if (n < 5)                            continue;
        if (buf[3] != LE_ADV_REPORT)          continue;

        uint8_t  num_reports = buf[4];
        uint8_t *p           = &buf[5];

        for (int i = 0; i < num_reports; i++) {
            uint8_t  evt_type  = *p++;
            uint8_t  addr_type = *p++;
            uint8_t *addr      = p;  p += 6;
            uint8_t  data_len  = *p++;
            uint8_t *data      = p;  p += data_len;
            int8_t   rssi      = (int8_t)*p++;

            /* header line */
            printf("[%s] %02X:%02X:%02X:%02X:%02X:%02X  rssi=%4d dBm  (%s)\n",
                evt_type_str(evt_type),
                addr[5], addr[4], addr[3], addr[2], addr[1], addr[0],
                rssi,
                addr_type == 0x00 ? "public" : "random");

            /* AD payload */
            if (data_len > 0)
                parse_ad(data, data_len);
        }
    }
}


/* 
 *
 * Bluetooth Core Spec Vol 4, Part E, Section 7.8.5
 * Parameters (15 bytes):
 *   Advertising_Interval_Min  2 bytes  LE
 *   Advertising_Interval_Max  2 bytes  LE
 *   Advertising_Type          1 byte   0x03 = ADV_NONCONN_IND
 *   Own_Address_Type          1 byte   0x00 = public
 *   Peer_Address_Type         1 byte
 *   Peer_Address              6 bytes
 *   Advertising_Channel_Map   1 byte   0x07 = all 3 channels
 *   Advertising_Filter_Policy 1 byte   0x00 = all devices
*/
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

/* --------------------------------------------------------------------------
 * le_set_adv_data — HCI_LE_Set_Advertising_Data (0x2008)
 *
 * Bluetooth Core Spec Vol 4, Part E, Section 7.8.7
 * Parameters (32 bytes fixed):
 *   Advertising_Data_Length   1 byte   total bytes of AD structures used
 *   Advertising_Data         31 bytes  AD structures, zero-padded
 *
 * AD structure format (BT GAP spec):
 *   [length] [type] [data...]
 *   length = number of bytes that follow (type + data), NOT including itself
 *
 * Manufacturer Specific AD type = 0xFF:
 *   [length] [0xFF] [company_id LSB] [company_id MSB] [payload...]
 * --------------------------------------------------------------------------*/
static void le_set_adv_data(int sock)
{
    /* 32-byte command parameter block: [total_len] + [31 bytes AD data]     */
    uint8_t params[32];
    memset(params, 0, sizeof(params));

    /* Build the Manufacturer Specific AD structure starting at params[1]    */
    uint8_t *ad  = params + 1;     /* AD structures go here                  */
    uint8_t *p   = ad;

    /* AD length field = type byte + company_id (2) + payload               */
    uint8_t ad_body_len = 1 + 2 + PAYLOAD_LEN;

    *p++ = ad_body_len;            /* AD length (bytes after this field)     */
    *p++ = 0xCC;                   /* AD type: Manufacturer Specific Data    */
    *p++ = COMPANY_ID & 0xFF;      /* company_id LSB                         */
    *p++ = (COMPANY_ID >> 8);      /* company_id MSB                         */
    memcpy(p, PAYLOAD, PAYLOAD_LEN);
    p += PAYLOAD_LEN;

    /* Second AD structure: Complete Local Name (0x09) — this is what scanner
     * apps display as the device name.                                       */
    *p++ = 1 + LOCAL_NAME_LEN;     /* AD length = type byte + name bytes      */
    *p++ = 0x09;                   /* AD type: Complete Local Name            */
    memcpy(p, LOCAL_NAME, LOCAL_NAME_LEN);
    p += LOCAL_NAME_LEN;

    params[0] = (uint8_t)(p - ad); /* Advertising_Data_Length (both structs) */

    send_cmd(sock, OP_LE_SET_ADV_DATA, params, sizeof(params));

    uint8_t status = wait_cmd_complete(sock, OP_LE_SET_ADV_DATA);
    if (status != 0) {
        fprintf(stderr, "[adv] LE Set Adv Data failed: 0x%02X\n", status);
        exit(1);
    }
    printf("[adv] LE Set Advertising Data: OK  (AD bytes: %u)\n", params[0]);
}

/* --------------------------------------------------------------------------
 * le_set_adv_enable — HCI_LE_Set_Advertise_Enable (0x200A)
 *
 * Bluetooth Core Spec Vol 4, Part E, Section 7.8.9
 * Parameters (1 byte):
 *   Advertising_Enable  0x01 = start, 0x00 = stop
 * --------------------------------------------------------------------------*/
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

int main(void)
{
    /* to stop the scan loop gracefully on relevant signal */
    struct sigaction sa = { 0 };
    sa.sa_handler = on_signal;
    sigaction(SIGINT,  &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    printf("[scan] taking exclusive control of hci%d\n", HCI_DEV_ID);

    /* 1. bring the adapter DOWN so HCI_CHANNEL_USER bind succeeds           */
    int ctl = socket(AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI);
    if (ctl < 0) { perror("socket (ctl)"); return 1; }
    if (ioctl(ctl, HCIDEVDOWN, HCI_DEV_ID) < 0) {
        perror("ioctl HCIDEVDOWN");
        close(ctl);
        return 1;
    }
    close(ctl);

    /* 2. open the working socket                                             */
    int sock = socket(AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI);
    if (sock < 0) { perror("socket"); return 1; }

    struct sockaddr_hci hci_addr = {
        .hci_family  = AF_BLUETOOTH,
        .hci_dev     = HCI_DEV_ID,
        .hci_channel = HCI_CHANNEL_USER,
    };
    if (bind(sock, (struct sockaddr *)&hci_addr, sizeof(hci_addr)) < 0) {
        perror("bind (HCI_CHANNEL_USER)");
        close(sock);
        return 1;
    }
    hci_reset(sock);
    /*start advertising - and than scan*/
    le_set_adv_params(sock);
    le_set_adv_data(sock);
    le_set_adv_enable(sock, 0x01);

    printf("[adv] broadcasting  company=0x%04X  payload=", COMPANY_ID);
    for (size_t i = 0; i < PAYLOAD_LEN; i++)
        printf("%02X", PAYLOAD[i]);
    printf("\nNow starting to scan!\n");

    set_event_mask(sock);
    le_set_event_mask(sock);
    le_set_scan_params(sock);
    le_set_scan_enable(sock, 0x01);

    /* 4. read advertising reports until Ctrl+C                              */
    scan_loop(sock);

    /* 5. clean up                                                            */
    le_set_scan_enable(sock, 0x00);
    close(sock);
    printf("[scan] stopped (adapter handed back to the system)\n");
    return 0;
}
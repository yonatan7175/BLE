#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <bluetooth/bluetooth.h>
#include <bluetooth/hci.h>


//consig
#define HCI_DEV_ID      0                  
#define COMPANY_ID      0xACDC
#define ADV_INTERVAL    0x0640
static const uint8_t PAYLOAD[]  = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0xA };
#define PAYLOAD_LEN     ((uint8_t)sizeof(PAYLOAD))

/* Name shown by scanner apps (Complete Local Name, AD type 0x09).
 * Keep it short: total adv data is capped at 31 bytes and the
 * manufacturer block already eats 4 + PAYLOAD_LEN of them.        */
static const char LOCAL_NAME[] = "ARAZONET";
#define LOCAL_NAME_LEN  ((uint8_t)(sizeof(LOCAL_NAME) - 1))  /* drop the '\0' */

//HCI ops
#define OP_RESET                 0x0C03  
#define OP_LE_SET_ADV_PARAM      0x2006  
#define OP_LE_SET_ADV_DATA       0x2008
#define OP_LE_SET_ADV_ENABLE     0x200A

//HCI packet/event types
#define H4_CMD_PKT               0x01
#define H4_EVT_PKT               0x04
#define EVT_CMD_COMPLETE         0x0E

//buffer big enough for any HCI frame
#define HCI_BUF                  260

/*
opcode - the command id 
params - the parameters buffer for opcode
plen - params len
*/
static void send_cmd(int sock, uint16_t opcode,
                     const uint8_t *params, uint8_t plen)
{
    uint8_t buf[HCI_BUF];

    buf[0] = H4_CMD_PKT;          /* H4 packet indicator*/
    buf[1] = opcode & 0xFF;       
    buf[2] = (opcode >> 8) & 0xFF;
    buf[3] = plen;                 /* parameter total length*/
    if (plen)
        memcpy(buf + 4, params, plen);

    if (write(sock, buf, 4 + plen) < 0) {
        perror("write HCI cmd");
        exit(1);
    }
}

/*
waits untill a command is compilted is sent for the input opcode

*/
static uint8_t wait_cmd_complete(int sock, uint16_t opcode)
{
    uint8_t buf[HCI_BUF];

    for (;;) {
        ssize_t len = read(sock, buf, sizeof(buf));
        if (len < 0) {
            perror("read HCI event");
            exit(1);
        }

        /* buf[0] = H4 type, buf[1] = event code                            */
        if (buf[0] != H4_EVT_PKT)       continue;  /* not an event          */
        if (buf[1] != EVT_CMD_COMPLETE)  continue;  /* not cmd complete      */
        if (len < 7)                     continue;  /* too short             */

        /* buf[4..5] = opcode of the completed command (little-endian)       */
        uint16_t ev_op = (uint16_t)buf[4] | ((uint16_t)buf[5] << 8);
        if (ev_op != opcode)             continue;  /* different command     */

        return buf[6]; /* status byte: 0x00 = success                        */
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

/* --------------------------------------------------------------------------
 * hci_reset — HCI_Reset (0x0C03)
 *
 * After taking exclusive control via HCI_CHANNEL_USER the controller may
 * still carry state bluetoothd left behind (e.g. it had been put into
 * *extended* advertising mode, which makes the legacy advertising commands
 * return Command Disallowed 0x0C). HCI_Reset returns it to a clean state.
 * --------------------------------------------------------------------------*/
static void hci_reset(int sock)
{
    send_cmd(sock, OP_RESET, NULL, 0);

    uint8_t status = wait_cmd_complete(sock, OP_RESET);
    if (status != 0) {
        fprintf(stderr, "[adv] HCI Reset failed: 0x%02X\n", status);
        exit(1);
    }
    printf("[adv] HCI Reset: OK\n");
}

/* --------------------------------------------------------------------------
 * main
 * --------------------------------------------------------------------------*/
int main(void)
{
    printf("[adv] taking exclusive control of hci%d\n", HCI_DEV_ID);

    /* 1. HCI_CHANNEL_USER requires the device to be DOWN before we bind, so
     *    that bluetoothd releases it and we get the radio to ourselves.
     *    HCIDEVDOWN is issued on a throwaway control socket.                 */
    int ctl = socket(AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI);
    if (ctl < 0) {
        perror("socket (ctl)");
        return 1;
    }
    if (ioctl(ctl, HCIDEVDOWN, HCI_DEV_ID) < 0) {
        perror("ioctl HCIDEVDOWN");
        close(ctl);
        return 1;
    }
    close(ctl);

    /* 2. create the HCI socket we'll actually drive                          */
    int sock = socket(AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI);
    if (sock < 0) {
        perror("socket");
        return 1;
    }

	//bind to hci0
    struct sockaddr_hci addr = {
        .hci_family  = AF_BLUETOOTH,
        .hci_dev     = HCI_DEV_ID,
        .hci_channel = HCI_CHANNEL_USER,
    };
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind (HCI_CHANNEL_USER)");
        close(sock);
        return 1;
    }

	//needs reset at first
    hci_reset(sock);
    le_set_adv_params(sock);
    le_set_adv_data(sock);
    le_set_adv_enable(sock, 0x01);

    printf("[adv] broadcasting  company=0x%04X  payload=", COMPANY_ID);
    for (size_t i = 0; i < PAYLOAD_LEN; i++)
        printf("%02X", PAYLOAD[i]);
    printf("\n[adv] Press Enter to stop...\n");

    getchar();

    /* 6. stop advertising. Closing the USER-channel socket releases the
     *    controller; bluetoothd will re-grab and re-init it. If it doesn't
     *    come back, run:  sudo hciconfig hci0 up   (or restart bluetooth).  */
    le_set_adv_enable(sock, 0x00);
    close(sock);
    printf("[adv] stopped (adapter handed back to the system)\n");
    return 0;
}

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
void le_set_adv_data(int sock, char* advertising_data, unsigned char adver_data_len);

/*
enable adver - with default zeros.
also starts scanning but doesn't read anything.
*/
int initiate_socket(void);

/*
returns a buffer of read packets in the format of. [addr, len_of_data, data]
*/
size_t read_data(int sock, char* inp_buff, size_t max_count);



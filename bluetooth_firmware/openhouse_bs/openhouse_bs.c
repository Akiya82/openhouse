/*
 * openhouse Bluetooth app for the BCM20736 in HTC/Valve 1.0 base stations.
 *
 * Stock behaviour (HTC's app is the WICED Smart SDK 2.2.3 ota_firmware_upgrade sample, modified:
 * same System ID, manufacturer and Device Information handles):
 *   - GAP name "HTC BS", advertised as "HTC BS XXYYYY" (XX: low byte of the Bluetooth address,
 *     YYYY: low 16 bits of the station's serial)
 *   - power control: service 0xcb00, characteristic 0xcb01 (declaration 0x34, value 0x35). A 20-byte write
 *     12 <00 wake | 02 sleep> <u16> <id u32 LE> 00*12 turns into "param set sys.standby 0|1" on
 *     the main MCU's UART console (115200 8N1). The id isn't checked: any id is accepted.
 *   - the WICED OTA upgrade service at 0xff00, unchanged from the SDK, so this app can always be
 *     replaced over the air.
 *
 * Added:
 *   - finds which BCM20736 pads are wired to the main MCU's UART: it sends "param get sys.standby"
 *     on every allowed RX/TX pair until the main MCU answers, and keeps the pair in NVRAM
 *   - reads the station's serial with "param get sys.name"
 *   - openhouse service: status (read) and shell (write = bytes to the main MCU's UART, notify =
 *     what the main MCU sends back)
 */
#include "bleprofile.h"
#include "bleapp.h"
#include "gpiodriver.h"
#include "string.h"
#include "stdio.h"
#include "platform.h"
#include "puart.h"
#include "devicelpm.h"
#include "ws_upgrade_ota.h"
#include "bleappfwu.h"

#define APP_ID              0xAABB      /* the stock app's id: tools that check it keep working */
#define APP_VERSION_MAJOR   4           /* stock is 2.11; 3.x-4.x is openhouse */
#define APP_VERSION_MINOR   7

#define HANDLE_POWER_VALUE          0x0035
#define HANDLE_OH_SERVICE           0x0060
#define HANDLE_OH_STATUS_VALUE      0x0062
#define HANDLE_OH_SHELL_VALUE       0x0064
#define HANDLE_OH_SHELL_CCCD        0x0065

#define NVRAM_ID_UART               0x21   /* 0x20 held 3.x pairs found without P13 */
#define UART_MAGIC                  0x4F48      /* "OH" */

/* openhouse service and characteristics (UUIDs reversed, as the SDK wants them) */
#define UUID_OH_SERVICE  0x01,0x00,0x5e,0x0f,0x48,0x4f,0x70,0x8f,0x2a,0x45,0x8c,0x1d,0x6f,0xb0,0x2e,0x5a
#define UUID_OH_STATUS   0x02,0x00,0x5e,0x0f,0x48,0x4f,0x70,0x8f,0x2a,0x45,0x8c,0x1d,0x6f,0xb0,0x2e,0x5a
#define UUID_OH_SHELL    0x03,0x00,0x5e,0x0f,0x48,0x4f,0x70,0x8f,0x2a,0x45,0x8c,0x1d,0x6f,0xb0,0x2e,0x5a

const WS_UPGRADE_APP_INFO WsUpgradeAppInfo = { APP_ID, APP_VERSION_MAJOR, APP_VERSION_MINOR };

const UINT8 oh_gatt_database[] =
{
    PRIMARY_SERVICE_UUID16 (0x0001, UUID_SERVICE_GATT),

    PRIMARY_SERVICE_UUID16 (0x0014, UUID_SERVICE_GAP),
    CHARACTERISTIC_UUID16 (0x0015, 0x0016, UUID_CHARACTERISTIC_DEVICE_NAME,
                           LEGATTDB_CHAR_PROP_READ, LEGATTDB_PERM_READABLE, 16),
        'H','T','C',' ','B','S',0,0,0,0,0,0,0,0,0,0,
    CHARACTERISTIC_UUID16 (0x0017, 0x0018, UUID_CHARACTERISTIC_APPEARANCE,
                           LEGATTDB_CHAR_PROP_READ, LEGATTDB_PERM_READABLE, 2),
        BIT16_TO_8(APPEARANCE_GENERIC_TAG),

    /* stock power control */
    PRIMARY_SERVICE_UUID16 (0x0032, 0xcb00),
    CHARACTERISTIC_UUID16_WRITABLE (0x0034, HANDLE_POWER_VALUE, 0xcb01,
                           LEGATTDB_CHAR_PROP_READ | LEGATTDB_CHAR_PROP_WRITE | LEGATTDB_CHAR_PROP_WRITE_NO_RESPONSE,
                           LEGATTDB_PERM_READABLE | LEGATTDB_PERM_WRITE_CMD | LEGATTDB_PERM_WRITE_REQ | LEGATTDB_PERM_VARIABLE_LENGTH, 20),
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,

    PRIMARY_SERVICE_UUID16 (0x004d, UUID_SERVICE_DEVICE_INFORMATION),
    CHARACTERISTIC_UUID16 (0x004e, 0x004f, UUID_CHARACTERISTIC_MANUFACTURER_NAME_STRING, LEGATTDB_CHAR_PROP_READ, LEGATTDB_PERM_READABLE, 8),
        'B','r','o','a','d','c','o','m',
    CHARACTERISTIC_UUID16 (0x0050, 0x0051, UUID_CHARACTERISTIC_MODEL_NUMBER_STRING, LEGATTDB_CHAR_PROP_READ, LEGATTDB_PERM_READABLE, 8),
        '2','.','1','1',0,0,0,0,
    CHARACTERISTIC_UUID16 (0x0052, 0x0053, UUID_CHARACTERISTIC_SYSTEM_ID, LEGATTDB_CHAR_PROP_READ, LEGATTDB_PERM_READABLE, 8),
        0x93,0xb8,0x63,0x80,0x5f,0x9f,0x91,0x71,

    /* openhouse */
    PRIMARY_SERVICE_UUID128 (HANDLE_OH_SERVICE, UUID_OH_SERVICE),
    CHARACTERISTIC_UUID128 (0x0061, HANDLE_OH_STATUS_VALUE, UUID_OH_STATUS,
                           LEGATTDB_CHAR_PROP_READ, LEGATTDB_PERM_READABLE, 20),
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    CHARACTERISTIC_UUID128_WRITABLE (0x0063, HANDLE_OH_SHELL_VALUE, UUID_OH_SHELL,
                           LEGATTDB_CHAR_PROP_WRITE | LEGATTDB_CHAR_PROP_WRITE_NO_RESPONSE | LEGATTDB_CHAR_PROP_NOTIFY,
                           LEGATTDB_PERM_WRITE_CMD | LEGATTDB_PERM_WRITE_REQ | LEGATTDB_PERM_VARIABLE_LENGTH, 20),
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    CHAR_DESCRIPTOR_UUID16_WRITABLE (HANDLE_OH_SHELL_CCCD, UUID_DESCRIPTOR_CLIENT_CHARACTERISTIC_CONFIGURATION,
                           LEGATTDB_PERM_READABLE | LEGATTDB_PERM_WRITE_REQ, 2),
        0x00,0x00,

    /* WICED OTA upgrade, unchanged from the SDK sample */
    PRIMARY_SERVICE_UUID128 (HANDLE_WS_UPGRADE_SERVICE, UUID_WS_UPGRADE_SERVICE),
    CHARACTERISTIC_UUID128_WRITABLE (HANDLE_WS_UPGRADE_CHARACTERISTIC_CONTROL_POINT,
                           HANDLE_WS_UPGRADE_CONTROL_POINT, UUID_WS_UPGRADE_CHARACTERISTIC_CONTROL_POINT,
                           LEGATTDB_CHAR_PROP_WRITE | LEGATTDB_CHAR_PROP_NOTIFY | LEGATTDB_CHAR_PROP_INDICATE,
                           LEGATTDB_PERM_WRITE_REQ | LEGATTDB_PERM_VARIABLE_LENGTH, 5),
        0x00,0x00,0x00,0x00,0x00,
    CHAR_DESCRIPTOR_UUID16_WRITABLE (HANDLE_WS_UPGRADE_CLIENT_CONFIGURATION_DESCRIPTOR,
                           UUID_DESCRIPTOR_CLIENT_CHARACTERISTIC_CONFIGURATION,
                           LEGATTDB_PERM_READABLE | LEGATTDB_PERM_WRITE_REQ, 2),
        0x00,0x00,
    CHARACTERISTIC_UUID128_WRITABLE (HANDLE_WS_UPGRADE_CHARACTERISTIC_DATA,
                           HANDLE_WS_UPGRADE_DATA, UUID_WS_UPGRADE_CHARACTERISTIC_DATA,
                           LEGATTDB_CHAR_PROP_WRITE | LEGATTDB_CHAR_PROP_WRITE_NO_RESPONSE,
                           LEGATTDB_PERM_VARIABLE_LENGTH | LEGATTDB_PERM_WRITE_REQ | LEGATTDB_PERM_WRITE_CMD, 20),
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    CHARACTERISTIC_UUID128 (HANDLE_WS_UPGRADE_CHARACTERISTIC_APP_INFO,
                           HANDLE_WS_UPGRADE_APP_INFO, UUID_WS_UPGRADE_CHARACTERISTIC_APP_INFO,
                           LEGATTDB_CHAR_PROP_READ, LEGATTDB_PERM_READABLE, 4),
        APP_ID & 0xff, (APP_ID >> 8) & 0xff, APP_VERSION_MAJOR, APP_VERSION_MINOR,
};

const BLE_PROFILE_CFG oh_cfg =
{
    /*.fine_timer_interval            =*/ 50,   // ms
    /*.default_adv                    =*/ 4,    // HIGH_UNDIRECTED_DISCOVERABLE
    /*.button_adv_toggle              =*/ 0,
    /*.high_undirect_adv_interval     =*/ 160,  // slots (100 ms)
    /*.low_undirect_adv_interval      =*/ 1024, // slots (640 ms)
    /*.high_undirect_adv_duration     =*/ 30,   // seconds, then low until restarted
    /*.low_undirect_adv_duration      =*/ 300,
    /*.high_direct_adv_interval       =*/ 0,
    /*.low_direct_adv_interval        =*/ 0,
    /*.high_direct_adv_duration       =*/ 0,
    /*.low_direct_adv_duration        =*/ 0,
    /*.local_name                     =*/ "HTC BS",
    /*.cod                            =*/ BIT16_TO_8(APPEARANCE_GENERIC_TAG), 0x00,
    /*.ver                            =*/ "3.00",
    /*.encr_required                  =*/ 0,    // SteamVR doesn't pair
    /*.disc_required                  =*/ 0,
    /*.test_enable                    =*/ 1,
    /*.tx_power_level                 =*/ 0x04,
    /*.con_idle_timeout               =*/ 0,
    /*.powersave_timeout              =*/ 0,
    /*.hdl                            =*/ {0x00, 0x00, 0x00, 0x00, 0x00},
    /*.serv                           =*/ {0x00, 0x00, 0x00, 0x00, 0x00},
    /*.cha                            =*/ {0x00, 0x00, 0x00, 0x00, 0x00},
    /*.findme_locator_enable          =*/ 0,
    /*.findme_alert_level             =*/ 0,
    /*.client_grouptype_enable        =*/ 0,
    /*.linkloss_button_enable         =*/ 0,
    /*.pathloss_check_interval        =*/ 0,
    /*.alert_interval                 =*/ 0,
    /*.high_alert_num                 =*/ 0,
    /*.mild_alert_num                 =*/ 0,
    /*.status_led_enable              =*/ 0,
    /*.status_led_interval            =*/ 0,
    /*.status_led_con_blink           =*/ 0,
    /*.status_led_dir_adv_blink       =*/ 0,
    /*.status_led_un_adv_blink        =*/ 0,
    /*.led_on_ms                      =*/ 0,
    /*.led_off_ms                     =*/ 0,
    /*.buz_on_ms                      =*/ 0,
    /*.button_power_timeout           =*/ 0,
    /*.button_client_timeout          =*/ 0,
    /*.button_discover_timeout        =*/ 0,
    /*.button_filter_timeout          =*/ 0,
#ifdef BLE_UART_LOOPBACK_TRACE
    /*.button_uart_timeout            =*/ 15,
#endif
};

/* The stack's PUART is on (with PUARTDISABLE it stays off and nothing is sent: 3.0-3.1 sent
 * zero bytes); the pads are chosen at run time (see uart_open). */
const BLE_PROFILE_PUART_CFG oh_puart_cfg =
{
    /*.baudrate   =*/ 115200,
    /*.txpin      =*/ PUARTDISABLE | 24,   /* as HTC's: off at boot, uart_open turns it on */
    /*.rxpin      =*/ PUARTDISABLE | 25,
};

/* Only the EEPROM write protect (P1, as the SDK's tag platform and so HTC's app): nothing else
 * is driven that isn't known to be ours. */
const BLE_PROFILE_GPIO_CFG oh_gpio_cfg =
{
    /*.gpio_pin =*/ { GPIO_PIN_WP, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
    /*.gpio_flag =*/ { GPIO_SETTINGS_WP, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
};

extern UINT8 rm_deviceBDAddr[6];
extern UINT8 bleapp_trace_enable;
extern UINT32 Config_DS_Location, Config_SS_Location;

/* EEPROM dump over the shell characteristic: "D" <u32 start> <u32 length> streams notifications
 * of <u24 offset LE> <u8 n> <n <= 16 bytes> from the serial flash; "L" answers 'L' <u32 active DS> <u32 active SS>.
 * Read-only (bleappfwu_readMem, as the OTA verify). */
static UINT32 dump_at, dump_end;   /* the chip's own address, little endian */

/* Peripheral UART pads (SDK hardware note, tables 3 and 4) */
static const UINT8 rx_pads[] = { 25, 33, 34, 2, 4 };   /* HTC: RX P25, TX P24 */
static const UINT8 tx_pads[] = { 24, 32, 31, 5, 0 };
#define N_RX (sizeof rx_pads)
#define N_TX (sizeof tx_pads)

typedef struct { UINT16 magic; UINT8 rx, tx; } UART_NV;

static UINT8  uart_found, uart_rx, uart_tx;
/* bit i: tx_pads[i] reads high against the pull-down (diagnostics only). The main MCU keeps its
 * UART receive pin pulled up, so our TX pad reads high exactly like this: skipping such pads
 * skipped the real one (P0 on a D7B1AD76). A pad on the main MCU's transmit line would be one of
 * the RX pads, which aren't driven. */
static UINT8  tx_driven;
static UINT8  rx_bytes[N_RX * N_TX];   /* bytes received while trying each pair */

static UINT8  sweep_index = 0xff;  /* pair being tried (rx * N_TX + tx), 0xff: idle */
static UINT16 sweep_wait;          /* ticks left on the pair being tried / until the next sweep */
static UINT8  sweeps;
static UINT8  connected;
static UINT16 shell_cccd;
static char   serial_text[9];
static UINT32 serial;
static UINT8  standby = 0xff;      /* main MCU's sys.standby as last read, 0xff unknown */
static UINT8  want = 0xff;         /* last power command: 0 wake, 1 sleep, 0xff none */
static UINT8  want_repeat;         /* seconds left to repeat it */
static UINT32 ticks;
static BD_ADDR no_addr = {0, 0, 0, 0, 0, 0};   /* as the SDK samples: never NULL */
static char   line[48];
static UINT8  line_len;
static UINT8  shell_out[512];  /* lhbs sends console output at ~1.3 KB/s */
static UINT16 shell_out_len;

static void oh_create(void);
static void oh_timeout(UINT32 arg);
static void oh_fine_timeout(UINT32 arg);
static void oh_connection_up(void);
static void oh_connection_down(void);
static void oh_adv_stopped(void);
static int  oh_write_handler(LEGATTDB_ENTRY_HDR *p);
static void oh_puart_rx(void *unused);
static void htc_link_on(void);

APPLICATION_INIT()
{
    bleapp_set_cfg((UINT8 *)oh_gatt_database, sizeof(oh_gatt_database), (void *)&oh_cfg,
                   (void *)&oh_puart_cfg, (void *)&oh_gpio_cfg, oh_create);
}

/* never sleep: the UART can't receive while the chip sleeps */
static UINT32 oh_lpm_query(LowPowerModePollType type, UINT32 context) { return 0; }

/* The PUART driver keeps 16 bytes and drops the rest; it only drains between our calls, so
 * waiting inside one call doesn't help (4.3-4.5 cut every command at 16 bytes). Bytes queue
 * here and leave at most 14 per 50 ms tick (uart_drain). */
static UINT8  txq[256];
static UINT8  txq_head, txq_tail;
static void uart_put(const UINT8 *p, int n)
{
    while (n-- > 0 && (UINT8)(txq_head + 1) != txq_tail) txq[txq_head++] = *p++;
}

static void uart_drain(void)
{
    UINT8 k;
    for (k = 0; k < 14 && txq_tail != txq_head; k++) puart_write(txq[txq_tail++]);
}

static void uart_send(const char *s)
{
    if (!uart_found && sweep_index == 0xff) return;
    uart_put((const UINT8 *)s, strlen(s));
}

static void status_update(void)
{
    BLEPROFILE_DB_PDU pdu;
    memset(&pdu, 0, sizeof pdu);
    pdu.len = 20;
    pdu.pdu[0] = APP_VERSION_MAJOR;
    pdu.pdu[1] = APP_VERSION_MINOR;
    pdu.pdu[2] = uart_found;
    pdu.pdu[3] = uart_found ? uart_rx : 0;
    pdu.pdu[4] = uart_found ? uart_tx : 0;
    pdu.pdu[5] = standby;
    pdu.pdu[6] = want;
    pdu.pdu[7] = sweeps;
    pdu.pdu[8] = (UINT8)serial; pdu.pdu[9] = (UINT8)(serial >> 8);
    pdu.pdu[10] = (UINT8)(serial >> 16); pdu.pdu[11] = (UINT8)(serial >> 24);
    pdu.pdu[12] = tx_driven;
    {   /* the pair that received the most, and how much */
        UINT8 i, best = 0;
        for (i = 1; i < N_RX * N_TX; i++) if (rx_bytes[i] > rx_bytes[best]) best = i;
        pdu.pdu[13] = best;
        pdu.pdu[14] = rx_bytes[best];
        pdu.pdu[15] = sweep_index;
    }
    bleprofile_WriteHandle(HANDLE_OH_STATUS_VALUE, &pdu);
}

static void advertise_name(void)
{
    BLE_ADV_FIELD adv[2];
    char name[16];
    sprintf(name, "HTC BS %02X%04X", rm_deviceBDAddr[0], (unsigned)(serial & 0xffff));
    adv[0].len = 2;
    adv[0].val = ADV_FLAGS;
    adv[0].data[0] = LE_GENERAL_DISCOVERABLE | BR_EDR_NOT_SUPPORTED;
    adv[1].len = strlen(name) + 1;
    adv[1].val = ADV_LOCAL_NAME_COMP;
    memcpy(adv[1].data, name, adv[1].len - 1);
    bleprofile_GenerateADVData(adv, 2);
}

/* the ROM's C library lacks these two */
static int starts(const char *s, const char *prefix)
{
    while (*prefix) if (*s++ != *prefix++) return 0;
    return 1;
}

static UINT32 hex32(const char *s)
{
    UINT32 v = 0;
    int i;
    for (i = 0; i < 8 && s[i]; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else return 0;
    }
    return v;
}

static void pad_release(UINT8 pad)
{
    gpio_configurePin(pad / 16, pad % 16, GPIO_INPUT_ENABLE, 0);
}

/* As HTC's app (2.11, disassembled): baud rate into the driver's config, pads, init, flow
 * control off, transmitter on (without puart_enableTx nothing is ever sent), then the RX
 * interrupt. */
static void uart_open(UINT8 rx, UINT8 tx)
{
    extern puart_UartConfig puart_config;
    UINT8 b;
    puart_config.baudrate = 115200;
    puart_selectUartPads(rx, tx, 0x00, 0x00);
    puart_init();
    puart_flowOff();
    puart_enableTx();
    bleprofile_PUARTRxOn();     /* HTC calls both; without them nothing left the chip (3.0-4.2) */
    bleprofile_PUARTTxOn();
    while (puart_rxFifoNotEmpty() && puart_read(&b)) {}
    P_UART_INT_CLEAR(P_UART_ISR_RX_AFF_MASK);
    P_UART_WATER_MARK_RX_LEVEL(1);
    P_UART_INT_ENABLE |= P_UART_ISR_RX_AFF_MASK;
    puart_rxCb = oh_puart_rx;
    puart_enableInterrupt();
    line_len = 0;
    htc_link_on();          /* after puart_init, as HTC: it opens the UART at boot, this per talk */
    txq_head = txq_tail = 0;
}

/* HTC's pin setup (2.11, disassembled, create @0x2058b6): P2 and P12 outputs low, P3, P4 (the
 * main MCU's reset), P14, P15 inputs, the UART pads P24/P25 inputs until the UART takes them,
 * P13 output low. P13 gates the UART path to the main MCU: before talking HTC sets it high, waits
 * 10 ms, writes 4 to 0x360088 and sets bit 2 at 0x3600ac, waits 20 ms and sends '\r'
 * (@0x205650); afterwards it sets P13 low (@0x2056b4). With P13 low nothing reached the main MCU
 * (3.0-4.0); done before puart_init, the writes were lost (4.1). Here P13 stays high once the
 * link is open. */
static void htc_pins(void)
{
    gpio_configurePin(0, 2, GPIO_OUTPUT_ENABLE, 0);
    gpio_configurePin(0, 3, GPIO_INPUT_ENABLE, 0);
    gpio_configurePin(0, 4, GPIO_INPUT_ENABLE, 1);
    gpio_configurePin(0, 12, GPIO_OUTPUT_ENABLE, 0);
    gpio_configurePin(0, 14, GPIO_INPUT_ENABLE, 1);
    gpio_configurePin(0, 15, GPIO_INPUT_ENABLE, 1);
    gpio_configurePin(1, 8, GPIO_INPUT_ENABLE, 0);
    gpio_configurePin(1, 9, GPIO_INPUT_ENABLE, 0);
    gpio_configurePin(0, 13, GPIO_OUTPUT_ENABLE, 0);
}

static void htc_link_on(void)
{
    gpio_setPinOutput(0, 13, 1);
    bleapputils_delayUs(10000);
    REG32(0x360088) = 4;
    REG32(0x3600ac) |= 4;
    bleapputils_delayUs(20000);
}

/* a TX candidate read high against a pull-down is driven by something else: leave it alone */
static void probe_tx_pads(void)
{
    int i;
    tx_driven = 0;
    for (i = 0; i < (int)N_TX; i++) {
        UINT8 p = tx_pads[i];
        gpio_configurePin(p / 16, p % 16, GPIO_INPUT_ENABLE | GPIO_PULL_DOWN, 0);
    }
    bleapputils_delayUs(1000);
    for (i = 0; i < (int)N_TX; i++) {
        UINT8 p = tx_pads[i];
        if (gpio_getPinInput(p / 16, p % 16)) tx_driven |= 1 << i;
        pad_release(p);
    }
}

static void found(UINT8 rx, UINT8 tx)
{
    UART_NV nv;
    uart_found = 1;
    uart_rx = rx;
    uart_tx = tx;
    sweep_index = 0xff;
    nv.magic = UART_MAGIC; nv.rx = rx; nv.tx = tx;
    bleprofile_WriteNVRAM(NVRAM_ID_UART, sizeof nv, (UINT8 *)&nv);
    uart_send("\r\nparam get sys.name\r\n");
    status_update();
}

static void handle_line(const char *l)
{
    if (starts(l, "sys.standby\t")) {
        const char *v = l + 12;
        if (!uart_found && sweep_index != 0xff)
            found(rx_pads[sweep_index / N_TX], tx_pads[sweep_index % N_TX]);
        standby = (*v == '1' || *v == 't') ? 1 : 0;
        status_update();
    } else if (starts(l, "sys.name\t")) {
        UINT32 s = hex32(l + 9);
        if (s) {
            serial = s;
            memcpy(serial_text, l + 9, 8);
            serial_text[8] = 0;
            advertise_name();
            status_update();
        }
    }
}

static void oh_puart_rx(void *unused)
{
    UINT8 b;
    while (puart_rxFifoNotEmpty() && puart_read(&b)) {
        if (!uart_found && sweep_index != 0xff && rx_bytes[sweep_index] < 255) rx_bytes[sweep_index]++;
        if (connected && (shell_cccd & 1) && shell_out_len < sizeof shell_out) shell_out[shell_out_len++] = b;
        if (b == '\r' || b == '\n') {
            if (line_len) { line[line_len] = 0; handle_line(line); }
            line_len = 0;
        } else if (line_len < sizeof line - 1) {
            line[line_len++] = (char)b;
        }
    }
    P_UART_INT_CLEAR(P_UART_ISR_RX_AFF_MASK);
    P_UART_INT_ENABLE |= P_UART_ISR_RX_AFF_MASK;
}

/* next RX/TX pair of the sweep, skipping TX pads something else drives */
static void sweep_next(void)
{
    UINT8 i = sweep_index == 0xff ? 0 : sweep_index + 1;
    if (sweep_index != 0xff) pad_release(tx_pads[sweep_index % N_TX]);
    if (i >= N_RX * N_TX) {
        sweep_index = 0xff;
        sweeps++;
        sweep_wait = 200;   /* 10 s, then again: the main MCU may still be booting */
        status_update();
        return;
    }
    sweep_index = i;
    uart_open(rx_pads[i / N_TX], tx_pads[i % N_TX]);
    uart_send("\r\nparam get sys.standby\r\n");
    sweep_wait = 6;         /* 300 ms: the command takes 2 ticks, then the answer */
}

static void oh_create(void)
{
    UART_NV nv;
    bleprofile_Init(bleprofile_p_cfg);
    bleprofile_GPIOInit(bleprofile_gpio_p_cfg);
    devlpm_registerForLowPowerQueries(oh_lpm_query, 0);

    bleprofile_regAppEvtHandler(BLECM_APP_EVT_LINK_UP, oh_connection_up);
    bleprofile_regAppEvtHandler(BLECM_APP_EVT_LINK_DOWN, oh_connection_down);
    bleprofile_regAppEvtHandler(BLECM_APP_EVT_ADV_TIMEOUT, oh_adv_stopped);
    legattdb_regWriteHandleCb((LEGATTDB_WRITE_CB)oh_write_handler);
    bleprofile_regTimerCb(oh_fine_timeout, oh_timeout);
    bleprofile_StartTimer();

    advertise_name();
    blecm_setTxPowerInADV(0);
    ws_upgrade_ota_init();

    htc_pins();
    if (bleprofile_ReadNVRAM(NVRAM_ID_UART, sizeof nv, (UINT8 *)&nv) == sizeof nv && nv.magic == UART_MAGIC) {
        uart_found = 1;
        uart_rx = nv.rx;
        uart_tx = nv.tx;
        uart_open(uart_rx, uart_tx);
        uart_send("\r\nparam get sys.name\r\nparam get sys.standby\r\n");
    } else {
        sweep_wait = 20;    /* 1 s after boot */
    }
    status_update();
    bleprofile_Discoverable(HIGH_UNDIRECTED_DISCOVERABLE, no_addr);
}

static void oh_connection_up(void)
{
    connected = 1;
    bleprofile_Discoverable(NO_DISCOVERABLE, no_addr);
    bleprofile_StopConnIdleTimer();
}

static void oh_connection_down(void)
{
    connected = 0;
    shell_cccd = 0;
    shell_out_len = 0;
    bleprofile_Discoverable(HIGH_UNDIRECTED_DISCOVERABLE, no_addr);
}

static void oh_adv_stopped(void)
{
    if (!connected) bleprofile_Discoverable(LOW_UNDIRECTED_DISCOVERABLE, no_addr);
}

static void send_want(void)
{
    if (want == 0xff || !uart_found) return;
    uart_send(want ? "\r\nparam set sys.standby 1\r\n" : "\r\nparam set sys.standby 0\r\n");
}

/* 1 s: repeat a power command for a few seconds (as stock: ~once a second), poll the state */
static void oh_timeout(UINT32 arg)
{
    if (arg != BLEPROFILE_GENERIC_APP_TIMER) return;
    if (want_repeat) { want_repeat--; send_want(); }
    status_update();
    if (uart_found && (ticks % 200) == 0) uart_send("\r\nparam get sys.standby\r\n");
    if (uart_found && !serial && (ticks % 100) == 0) uart_send("\r\nparam get sys.name\r\n");
    /* stored pads that never answer (30 s): search again */
    if (uart_found && standby == 0xff && ticks > 600) {
        uart_found = 0;
        sweep_index = 0xff;
        pad_release(uart_tx);
        sweep_wait = 1;
        ticks = 0;
        status_update();
    }
}

static void dump_step(void)
{
    UINT8 k;
    for (k = 0; k < 4 && dump_at < dump_end; k++) {
        UINT8 r[20];
        UINT8 n = dump_end - dump_at > 16 ? 16 : (UINT8)(dump_end - dump_at);
        r[0] = (UINT8)dump_at; r[1] = (UINT8)(dump_at >> 8); r[2] = (UINT8)(dump_at >> 16); r[3] = n;
        bleappfwu_readMem(r + 4, dump_at | INDIRECT_MEM_MAP_SF, n);   /* serial flash: DS at 0x4000 / 0xA000 */
        bleprofile_sendNotification(HANDLE_OH_SHELL_VALUE, r, 4 + n);
        dump_at += n;
    }
}

static void oh_fine_timeout(UINT32 arg)
{
    ticks++;
    uart_drain();
    if (connected && dump_at < dump_end) dump_step();
    if (uart_found || sweep_index != 0xff) oh_puart_rx(0);   /* in case the RX interrupt doesn't fire */
    if (!uart_found && sweep_wait && --sweep_wait == 0) sweep_next();
    if (shell_out_len && connected && (shell_cccd & 1)) {
        UINT16 sent = 0, i;
        UINT8 k;
        for (k = 0; k < 4 && sent < shell_out_len; k++) {     /* up to 1.6 KB/s */
            UINT8 n = shell_out_len - sent > 20 ? 20 : (UINT8)(shell_out_len - sent);
            bleprofile_sendNotification(HANDLE_OH_SHELL_VALUE, shell_out + sent, n);
            sent += n;
        }
        for (i = sent; i < shell_out_len; i++) shell_out[i - sent] = shell_out[i];
        shell_out_len -= sent;
    }
}

static int oh_write_handler(LEGATTDB_ENTRY_HDR *p)
{
    UINT16 handle = legattdb_getHandle(p);
    int    len    = legattdb_getAttrValueLen(p);
    UINT8 *v      = legattdb_getAttrValue(p);

    if (handle == HANDLE_POWER_VALUE) {
        if (len >= 2 && v[0] == 0x12) {
            if (v[1] == 0x00) want = 0;
            else if (v[1] == 0x02) want = 1;
            want_repeat = 5;
            send_want();
            status_update();
        }
    } else if (handle == HANDLE_OH_SHELL_VALUE && len >= 9 && v[0] == 'D') {
        dump_at = v[1] | v[2] << 8 | (UINT32)v[3] << 16 | (UINT32)v[4] << 24;
        dump_end = dump_at + (v[5] | v[6] << 8 | (UINT32)v[7] << 16 | (UINT32)v[8] << 24);
    } else if (handle == HANDLE_OH_SHELL_VALUE && len >= 1 && v[0] == 'L') {
        UINT8 r[9];
        r[0] = 'L';
        r[1] = (UINT8)Config_DS_Location; r[2] = (UINT8)(Config_DS_Location >> 8);
        r[3] = (UINT8)(Config_DS_Location >> 16); r[4] = (UINT8)(Config_DS_Location >> 24);
        r[5] = (UINT8)Config_SS_Location; r[6] = (UINT8)(Config_SS_Location >> 8);
        r[7] = (UINT8)(Config_SS_Location >> 16); r[8] = (UINT8)(Config_SS_Location >> 24);
        bleprofile_sendNotification(HANDLE_OH_SHELL_VALUE, r, 9);
    } else if (handle == HANDLE_OH_SHELL_VALUE) {
        int i;
        (void)i;
        if (uart_found) uart_put(v, len);
    } else if (handle == HANDLE_OH_SHELL_CCCD && len == 2) {
        shell_cccd = v[0] | (v[1] << 8);
    } else if (handle == HANDLE_WS_UPGRADE_CONTROL_POINT && len >= 1) {
        ws_upgrade_ota_handle_command(v, len);
    } else if (handle == HANDLE_WS_UPGRADE_CLIENT_CONFIGURATION_DESCRIPTOR && len == 2) {
        ws_upgrade_ota_handle_configuration(v, len);
    } else if (handle == HANDLE_WS_UPGRADE_DATA && len > 0 && len <= WS_UPGRADE_MAX_DATA_LEN) {
        ws_upgrade_ota_handle_data(v, len);
    } else {
        return 0x80;
    }
    return 0;
}

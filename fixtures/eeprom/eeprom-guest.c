/* Cartridge-port serial EEPROM bit-bang guest (project-authored).

   A pinned-cc65 Lynx program that drives the 93C46/66/86 Microwire pins
   directly and records the results in RAM. It is built six times by
   scripts/build-eeprom-guest.sh with -DDEVICE=46|66|86 and -DORG8=0|1, and the
   built .lnx byte 60 is patched to the matching selector. It does not link the
   cc65 EEPROM library and contains no third-party code.

   Pins (see core/cart.c and the pinned cc65 eeprom46.s/66.s/86.s):
     CS    = cart counter bit 7, raised by 128 RCART0 accesses
     CLK   = cart counter bit 1, one full clock per four RCART0 accesses
     DI/DO = IODAT bit 4 gated by IODIR bit 4 (1 = drive DI, 0 = read DO)

   The guest exercises EWEN, WRITE, READ, ERASE, write-while-disabled and EWDS
   on units 0..3. Results go little-endian to $0400 (16-bit) or by byte to
   $0400 (8-bit); the completion marker $5A goes to $8000 and the guest then
   spins forever. */

#ifndef DEVICE
#error "DEVICE must be defined as 46, 66 or 86"
#endif
#ifndef ORG8
#error "ORG8 must be defined as 0 or 1"
#endif

#if DEVICE == 46
#define BASE_ADDR_BITS 6
#define DATA_SIZE 128
#elif DEVICE == 66
#define BASE_ADDR_BITS 8
#define DATA_SIZE 512
#elif DEVICE == 86
#define BASE_ADDR_BITS 10
#define DATA_SIZE 2048
#else
#error "DEVICE must be defined as 46, 66 or 86"
#endif

#if ORG8
#define ADDR_BITS (BASE_ADDR_BITS + 1)
#define DATA_BITS 8
#else
#define ADDR_BITS BASE_ADDR_BITS
#define DATA_BITS 16
#endif

#define RCART0 (*(volatile unsigned char *)0xFCB2)
#define SYSCTL1 (*(volatile unsigned char *)0xFD87)
#define IODIR (*(volatile unsigned char *)0xFD8A)
#define IODAT (*(volatile unsigned char *)0xFD8B)
#define RESULT ((volatile unsigned char *)0x0400)
#define MARKER (*(volatile unsigned char *)0x8000)

/* 128 counter increments raise CS (counter bit 7). */
static void cs_high(void)
{
    unsigned char i;
    for (i = 0; i < 64; i++) {
        RCART0 = 0;
        RCART0 = 0;
    }
}

/* A SYSCTL1 bit-0 change resets the counter; the 3 then 2 pair also ends the
   frame with CS low and clears the busy window. */
static void cs_low(void)
{
    SYSCTL1 = 3;
    SYSCTL1 = 2;
}

/* One clock bit: four RCART0 accesses raise and then lower counter bit 1. */
static void send_bit(unsigned char bit)
{
    IODIR = 0x1A;
    IODAT = (unsigned char)((bit != 0 ? 0x10 : 0x00) | 0x0B);
    RCART0 = 0;
    RCART0 = 0;
    RCART0 = 0;
    RCART0 = 0;
}

static unsigned char read_bit(void)
{
    unsigned char value;
    IODIR = 0x0A;
    RCART0 = 0;
    RCART0 = 0;
    RCART0 = 0;
    RCART0 = 0;
    value = (unsigned char)((IODAT >> 4) & 1);
    return value;
}

/* Start bit 1, two opcode bits and ADDR_BITS address bits, all MSB first. The
   leading cs_low resets the counter after the shim's cart reads and aborts any
   partial command, so CS rises exactly at counter 128. */
static void send_command(unsigned char opcode, unsigned int address)
{
    unsigned char i;
    cs_low();
    cs_high();
    send_bit(1);
    send_bit((unsigned char)((opcode >> 1) & 1));
    send_bit((unsigned char)(opcode & 1));
    for (i = ADDR_BITS; i > 0; i--) {
        send_bit((unsigned char)((address >> (i - 1)) & 1));
    }
}

/* DO reads low while busy. CS stays high through the wait, so no clock edge is
   generated; the closing cs_low ends the frame. */
static void poll_ready(void)
{
    IODIR = 0x0A;
    while ((IODAT & 0x10) == 0) {
    }
    IODIR = 0x1A;
    cs_low();
}

static void write_unit(unsigned int address, unsigned int value)
{
    unsigned char i;
    send_command(1, address);
    for (i = DATA_BITS; i > 0; i--) {
        send_bit((unsigned char)((value >> (i - 1)) & 1));
    }
    poll_ready();
}

static void erase_unit(unsigned int address)
{
    send_command(3, address);
    poll_ready();
}

static unsigned int read_unit(unsigned int address)
{
    unsigned char i;
    unsigned int value = 0;
    send_command(2, address);
    IODIR = 0x0A;
    for (i = 0; i < DATA_BITS; i++) {
        value = (unsigned int)((value << 1) | read_bit());
    }
    IODIR = 0x1A;
    cs_low();
    return value;
}

static void ewen(void)
{
    send_command(0, (unsigned int)((1u << ADDR_BITS) - 1u));
    cs_low();
}

static void ewds(void)
{
    send_command(0, 0);
    cs_low();
}

void main(void)
{
    unsigned int v0;
    unsigned int v1;
    unsigned int v2;
    unsigned int v3;

    ewen();
    write_unit(0, ORG8 ? 0x34 : 0x1234);
    v0 = read_unit(0);

    write_unit(1, ORG8 ? 0xA5 : 0xABCD);
    erase_unit(1);
    v1 = read_unit(1);

    ewds();
    write_unit(2, ORG8 ? 0x3C : 0x0F0F);
    v2 = read_unit(2);

    ewen();
    write_unit(3, ORG8 ? 0x5A : 0x5A5A);
    v3 = read_unit(3);

#if ORG8
    RESULT[0] = (unsigned char)(v0 & 0xFF);
    RESULT[1] = (unsigned char)(v1 & 0xFF);
    RESULT[2] = (unsigned char)(v2 & 0xFF);
    RESULT[3] = (unsigned char)(v3 & 0xFF);
#else
    RESULT[0] = (unsigned char)(v0 & 0xFF);
    RESULT[1] = (unsigned char)(v0 >> 8);
    RESULT[2] = (unsigned char)(v1 & 0xFF);
    RESULT[3] = (unsigned char)(v1 >> 8);
    RESULT[4] = (unsigned char)(v2 & 0xFF);
    RESULT[5] = (unsigned char)(v2 >> 8);
    RESULT[6] = (unsigned char)(v3 & 0xFF);
    RESULT[7] = (unsigned char)(v3 >> 8);
#endif

    MARKER = 0x5A;
    for (;;) {
    }
}

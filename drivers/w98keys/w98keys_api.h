/*
 * w98keys_api.h - interface between W98KEYS.VXD and the programs that use it,
 * FNKEYS.EXE and LAPMGR.EXE (DeviceIoControl).
 *
 * The VxD does the port I/O they need, each request start to finish without
 * another request in between; the addresses are the machine's (machine.h):
 *   - embedded controller (ports 62h / 66h): read a byte; write the two
 *     hotkey-reporting bytes (MACHINE_EC_ENHK, MACHINE_EC_ENCR) and nothing
 *     else; take a pending event (query 84h) and, for the hotkey event, the
 *     hotkey code (MACHINE_EC_HKDA);
 *   - backlight: the machine's LBB register, only on its graphics chip.
 */
#ifndef W98KEYS_API_H
#define W98KEYS_API_H

#define W98KEYS_VERSION     1
#define W98KEYS_IOCTL       1       /* in and out: W98KEYS_REQ */

#define W98KEYS_OP_VERSION  0       /* -> value = W98KEYS_VERSION */
#define W98KEYS_OP_EC_READ  1       /* addr -> value */
#define W98KEYS_OP_EC_WRITE 2       /* addr (MACHINE_EC_ENHK or _ENCR), value */
#define W98KEYS_OP_POLL     3       /* -> status = EC status, value = event (0 none),
                                       addr = hotkey code (HKDA) after the hotkey event */
#define W98KEYS_OP_LBB_GET  4       /* -> value */
#define W98KEYS_OP_LBB_SET  5       /* value (MACHINE_BL_MIN..FFh) -> value read back */

#define W98KEYS_OK          0
#define W98KEYS_TIMEOUT     1       /* the EC did not answer */
#define W98KEYS_REFUSED     2       /* not allowed (address, value, graphics chip) */

typedef struct {
    unsigned long op, addr, value, status, result;
} W98KEYS_REQ;

#endif

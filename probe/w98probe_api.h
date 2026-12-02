/*
 * w98probe_api.h - interface between W98PROBE.VXD and LAPPROBE.EXE
 * (DeviceIoControl). The VxD only reads: physical memory, PCI configuration
 * space, and the embedded controller through its standard ports (62h / 66h)
 * with the read command (80h) and the event query (84h).
 */
#ifndef W98PROBE_API_H
#define W98PROBE_API_H

#define W98PROBE_VERSION        1
#define W98PROBE_IOCTL          1       /* in and out: W98PROBE_REQ */

#define W98PROBE_OP_VERSION     0       /* -> value = W98PROBE_VERSION */
#define W98PROBE_OP_PHYS_READ   1       /* addr (physical), value = bytes (1..W98PROBE_DATA) -> data */
#define W98PROBE_OP_PCI_READ    2       /* addr = bus << 16 | dev << 11 | fn << 8 | offset -> value (32 bits) */
#define W98PROBE_OP_EC_STATUS   3       /* -> value = port 66h */
#define W98PROBE_OP_EC_READ     4       /* addr (0..FFh) -> value */
#define W98PROBE_OP_EC_QUERY    5       /* -> value = the pending event's number (0: none) */

#define W98PROBE_OK             0
#define W98PROBE_TIMEOUT        1       /* the embedded controller did not answer */
#define W98PROBE_REFUSED        2       /* a request this VxD does not serve */
#define W98PROBE_NO_MAP         3       /* Windows would not map the memory */

#define W98PROBE_DATA           4096

typedef struct {
    unsigned long op, addr, value, status;
    unsigned char data[W98PROBE_DATA];
} W98PROBE_REQ;

#endif

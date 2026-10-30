#ifndef HCI_TRANSPORT_SMD_H
#define HCI_TRANSPORT_SMD_H
#include "hci_transport.h"
#include "bluetooth.h"
const hci_transport_t * hci_transport_smd_instance(void);
void hci_transport_smd_set_bd_addr(const bd_addr_t addr);
#endif

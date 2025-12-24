#include <e1000.h>
#include <type.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/list.h>
#include <os/smp.h>

static LIST_HEAD(send_block_queue);
static LIST_HEAD(recv_block_queue);

static void net_unblock_send(void) {
    while (!list_is_empty(&send_block_queue))
        do_unblock(send_block_queue.next);
}

static void net_unblock_recv(void) {
    while (!list_is_empty(&recv_block_queue))
        do_unblock(recv_block_queue.next);
}

int do_net_send(void *txpacket, int length)
{
    // TODO: [p5-task1] Transmit one network packet via e1000 device
    int sent;
    while ((sent = e1000_transmit(txpacket, length)) < 0) {
        // TODO: [p5-task3] Call do_block when e1000 transmit queue is full
        do_block(&current_running->list_node, &send_block_queue);
        // TODO: [p5-task4] Enable TXQE interrupt if transmit queue is full
        e1000_write_reg(e1000, E1000_IMS, E1000_IMS_TXQE);
        do_scheduler();
    }

    return sent;  // Bytes it has transmitted
}

int do_net_recv(void *rxbuffer, int pkt_num, int *pkt_lens)
{
    // TODO: [p5-task2] Receive one network packet via e1000 device
    if (pkt_num <= 0) {
        return 0;
    }

    int received = 0;
    for (int i = 0; i < pkt_num; i++) {
        int len;
        while ((len = e1000_poll((uint8_t *)rxbuffer + received)) <= 0) {
            do_block(&current_running->list_node, &recv_block_queue);
            do_scheduler();
        }
        if (pkt_lens) {
            pkt_lens[i] = len;
        }
        received += len;
    }
    // TODO: [p5-task3] Call do_block when there is no packet on the way

    return received;  // Bytes it has received
}

void net_handle_irq(void)
{
    // TODO: [p5-task4] Handle interrupts from network device
    uint32_t icr = e1000_read_reg(e1000, E1000_ICR);
    if (icr & E1000_ICR_TXQE) {
        e1000_write_reg(e1000, E1000_IMC, E1000_IMC_TXQE);
        net_unblock_send();
    }
    if (icr & E1000_ICR_RXDMT0) {
        net_unblock_recv();
    }
}
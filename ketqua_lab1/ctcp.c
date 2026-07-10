/******************************************************************************
 * ctcp.c
 * ------
 * Implementation of cTCP done here. This is the only file you need to change.
 * Look at the following files for references and useful functions:
 *   - ctcp.h: Headers for this file.
 *   - ctcp_iinked_list.h: Linked list functions for managing a linked list.
 *   - ctcp_sys.h: Connection-related structs and functions, cTCP segment
 *                 definition.
 *   - ctcp_utils.h: Checksum computation, getting the current time.
 *
 *****************************************************************************/

#include "ctcp.h"
#include "ctcp_linked_list.h"
#include "ctcp_sys.h"
#include "ctcp_utils.h"

#define MAX_RETRANSMIT 5

/**
 * Connection state.
 *
 * Stores per-connection information such as the current sequence number,
 * unacknowledged packets, etc.
 *
 * You should add to this to store other fields you might need.
 */
struct ctcp_state {
  struct ctcp_state *next;  /* Next in linked list */
  struct ctcp_state **prev; /* Prev in linked list */

  conn_t *conn;             /* Connection object -- needed in order to figure
                               out destination when sending */
  linked_list_t *segments;  /* Linked list of segments sent to this connection.
                               It may be useful to have multiple linked lists
                               for unacknowledged segments, segments that
                               haven't been sent, etc. Lab 1 uses the
                               stop-and-wait protocol and therefore does not
                               necessarily need a linked list. You may remove
                               this if this is the case for you */

  /* FIXME: Add other needed fields. */

  /*state cua segment gui*/
  uint32_t tx_seqno;            /* so thu tu sequence gui tiep theo */
  uint32_t tx_ackno;            /* so thu tu sequence cua goi ack tra lai*/
  size_t unacked_len;        /* kich thuoc du lieu chua duoc ack */

  /*state cua segment nhan*/
  uint32_t rx_seqno;            /* so thu tu sequence da nhan */
  uint32_t rx_ackno;            /* ack nhan duoc tu ben gui*/
  uint32_t last_ackno;       /* ack cuoi cung nhan duoc */

  /*window size*/
  uint16_t recv_window;        /* kich thuoc cua receive window */
  uint16_t send_window;        /* kich thuoc cua send window */

  /*cac trang thai can xu li*/
  bool ack_waitting;         /* co nhan duoc ack chua */
  bool eof_sent;             /* EOF segment da duoc gui */
  bool fin_sent;             /* FIN segment da duoc gui */
  bool fin_received;         /* FIN segment da duoc nhan */

  /*Dem thoi gian timeout*/
  uint32_t timer;            /* Timer cho ham ctcp_timer */
  uint32_t rt_timeout;        /* Retransmission timeout */
  uint32_t last_time_send;     /*time gui goi tin bat dau tinh timeout*/

  size_t space_available;   /*STDOUT con du cho trong cho output khong*/

  bool waiting_close;       /*client timeout to close*/
};

/**
 * Linked list of connection states. Go through this in ctcp_timer() to
 * resubmit segments and tear down connections.
 */
static ctcp_state_t *state_list;

/* FIXME: Feel free to add as many helper functions as needed. Don't repeat
          code! Helper functions make the code clearer and cleaner. */


/**
 * in thong tin ca truong cua segment */          
void debug_printf_infor_segment(ctcp_segment_t * segment) {
  fprintf(stderr, "seq=%u\n", ntohl(segment->seqno));
  fprintf(stderr, "ack=%u\n", ntohl(segment->ackno));
  fprintf(stderr, "len=%u\n", ntohs(segment->len));
  fprintf(stderr, "flags=%02x\n", segment->flags);
  fprintf(stderr, "window=%u\n", ntohs(segment->window));
  fprintf(stderr, "cksum=%04x\n", segment->cksum);
}

          


ctcp_state_t *ctcp_init(conn_t *conn, ctcp_config_t *cfg) {
  /* Connection could not be established. */
  if (conn == NULL) {
    return NULL;
  }

  /* Established a connection. Create a new state and update the linked list
     of connection states. */
  ctcp_state_t *state = calloc(sizeof(ctcp_state_t), 1);
  state->next = state_list;
  state->prev = &state_list;
  if (state_list)
    state_list->prev = &state->next;
  state_list = state;

  /* Set fields. */
  state->conn = conn;
  /* FIXME: Do any other initialization here. */

  state->segments = ll_create(); /*Tao danh sach luu tru cac segment*/

  /*Khoi tao cac truong */
  state->tx_seqno = 1; /*theo de thi stt cac sequence bat dau bang 1*/
  state->rx_seqno = 1;
  state->tx_ackno = 1;
  state->rx_ackno = 1;
  state->last_ackno = 1;
  state->unacked_len = 0; 

  state->recv_window = cfg->recv_window;
  state->send_window = cfg->send_window;
  state->timer = cfg->timer;
  state->rt_timeout = cfg->rt_timeout;
  state->last_time_send = 0;

  state->ack_waitting = false;
  state->eof_sent = false;
  state->fin_sent = false;
  state->fin_received = false;
  state->space_available = 0;

  state->waiting_close = false;
  
  return state;
}

void ctcp_destroy(ctcp_state_t *state) {
  /* Update linked list. */
  if (state->next)
    state->next->prev = state->prev;

  *state->prev = state->next;
  conn_remove(state->conn);

  /* FIXME: Do any other cleanup here. */

  free(state);
  end_client();
}

void ctcp_read(ctcp_state_t *state) {
  /* FIXME */

  /*Ham se duoc tu dong goi khi co du lieu o STDIN*/
  /*ack_waitting ddang wait ack khong gui segment moi*/
  if (state->ack_waitting) {
  fprintf(stderr, "[DEBUG] Waiting for ACK, cannot send new data\n");
  return;
  }

  /*Da nhan EOF va gui FIN khong gui du lieu moi*/
  if (state->fin_sent) {
    fprintf(stderr, "[DEBUG] FIN already sent, cannot send new data\n");
    return;
  }
  /*Read data tu stdin vao buffer*/
  char buffer[MAX_SEG_DATA_SIZE];
  int bytes_read = conn_input(state->conn, buffer, MAX_SEG_DATA_SIZE);
  int bytes_sent = 0;

  /*Create a segment.*/
  ctcp_segment_t *segment;
  if (bytes_read > 0) {     /*co du lieu tu STDIN */
    /*data segment*/
    fprintf(stderr, "[DEBUG] STDIN have data\n");
    segment = calloc(1, sizeof(ctcp_segment_t) + bytes_read);
    segment->seqno = htonl(state->tx_seqno);
    segment->ackno = htonl(state->tx_ackno);
    segment->len = htons((uint16_t)(sizeof(ctcp_segment_t) + bytes_read));
    segment->flags = htonl(ACK); 
    segment->window = htons(state->recv_window);
    memcpy(segment->data, buffer, bytes_read);
    segment->cksum = 0;
    segment->cksum = cksum(segment, ntohs(segment->len));

    debug_printf_infor_segment(segment);
    fprintf(stderr, "timeout: %u\n", state->rt_timeout);

    /*Storage the segment vao linklist segment*/
    ll_add(state->segments, segment);

    /*Send the segment*/
    bytes_sent = conn_send(state->conn, segment, sizeof(ctcp_segment_t) + bytes_read);
    /*Gui bytes_sent byte*/
    if (bytes_sent > 0) {     
        fprintf(stderr, "[DEBUG] Data segment sent\n");
        state->tx_seqno += bytes_sent - sizeof(ctcp_segment_t);
        state->unacked_len = bytes_sent - sizeof(ctcp_segment_t);
       state->ack_waitting = true;                         /*doi ACK*/
       state->last_time_send = current_time();             /*bat dau tinh thoi gian timeout cho goi tin*/
    }
    else {
      /*Error sending segment*/
      fprintf(stderr, "[DEBUG] Can't send segment\n");
    }
  }
  else if (bytes_read == -1) {   /*Doc duoc EOF tu STDIN*/
    fprintf(stderr, "[DEBUG] STDIN EOF received\n");
    
    /*Create FIN segment*/
    segment = calloc(1, sizeof(ctcp_segment_t));
    segment->seqno = htonl(state->tx_seqno);
    segment->ackno = htonl(state->tx_ackno);
    segment->len = htons(sizeof(ctcp_segment_t));
    if (state->fin_received)
      segment->flags = htonl(FIN | ACK);
    else
      segment->flags = htonl(FIN);
    segment->window = htons(state->recv_window);
    segment->cksum = 0;
    segment->cksum = cksum(segment, ntohs(segment->len));

    debug_printf_infor_segment(segment);

    /*Storage the segment vao linklist segment*/
    ll_add(state->segments, segment);
    /*Send the segment*/
    bytes_sent = conn_send(state->conn, segment, sizeof(ctcp_segment_t));

    /*Gui FIN segment thanh cong*/
    if (bytes_sent > 0) {
        fprintf(stderr, "[DEBUG] FIN segment sent\n");
        state->fin_sent = true;                        /*Set trang thai la da gui FIN*/
        state->tx_seqno += 1;
        state->unacked_len = 1;
        state->ack_waitting = true;                     /*doi ACK*/  
        state->last_time_send = current_time();         /*bat dau tinh thoi gian timeout cho goi tin*/
    }
    else {
      /*Error sending segment*/
      fprintf(stderr, "[DEBUG] Can't send segment\n");
    }
  }
  else {  /*loi khong doc duoc du lieu tu STDIN*/
    /*No data to read*/
    fprintf(stderr, "[DEBUG] No input to read\n");
  }
}

void ctcp_receive(ctcp_state_t *state, ctcp_segment_t *segment, size_t len) {
  /*Ham se tu dong goi khi co segment toi*/
  /* FIXME */
  if (state == NULL || segment == NULL) {
    return;
  }

  /*Xu li truncated segment*/
  if (ntohs(segment->len) > len) {  /*Kich thuoc thuc te nhan duoc < kich thuoc khai bao trong header*/
    free(segment);
    return;                         /*drop goi tin*/        
  }

  /*luu lai cac truong theo hosst cho de sai*/
  ctcp_segment_t *segment_received = segment;
  uint16_t len_received = ntohs(segment_received->len);
  uint32_t seqno_received = ntohl(segment_received->seqno);
  uint32_t ackno_received = ntohl(segment_received->ackno);
  uint32_t flags_received = ntohl(segment_received->flags);
  uint16_t cksum_received = segment_received->cksum;
  char *data_received = segment_received->data;

  /*Kiem tra checksum*/
  segment_received->cksum = 0;                /*dua lai truong checksum ve 0 truoc*/
  int chksum_calculated = cksum(segment_received, len_received);   /*tinh toan lai checksum voi segment nhan*/
  if (chksum_calculated != cksum_received) {                       /*so sanh checksum tinh duoc voi trong truong header*/
    /*Checksum mismatch, discard the segment*/
    fprintf(stderr, "[DEBUG] Checksum mismatch, discarding segment\n");
    free(segment_received);
    return;                                                        /*drop goi tin neu khong trung checksum*/
  } 
  else {
    /*checksum ok*/
    fprintf(stderr, "[DEBUG] Checksum ok\n");
    /*Type of segment*/
    fprintf(stderr, "[DEBUG] flags received little-endian: %x\n", flags_received);

    /*Xu li goi tin nhan duoc la piggybacked ACK + FIN*/
    if ((flags_received & (ACK | FIN)) == (ACK | FIN)) {
      fprintf(stderr, "[DEBUG] Received piggybacked ACK + FIN\n");

      /*Xu li ACK*/
      if (ackno_received > state->last_ackno) {                     /*ackno nhan duoc > ack cuoi cung nhan duoc truoc do*/          
        state->unacked_len -= (ackno_received - state->last_ackno); /*tinh lai kich thuoc goi tin chua ACK*/
        state->last_ackno = ackno_received;                         /*cap nhat ack cuoi cung nhan duoc*/
        if (state->tx_seqno == state->last_ackno) {                 /*tat ca byte da gui deu duoc ack*/
          state->rx_ackno = state->last_ackno; 
          state->ack_waitting = false;                              /*ket thuc qua trinh wait ACK va co the gui segment moi*/
        }
      }

      /*FIN handle*/   
      /* -> FIN*/
      /*<- FIN + ACK*/
      /*-> ACK -> teardown server*/
      state->fin_received = true;                                   
      state->tx_ackno = seqno_received + 1;

      /*Send ACK for piggyback FIN segment*/
      ctcp_segment_t *ack_segment = calloc(1, sizeof(ctcp_segment_t));
      ack_segment->seqno = htonl(state->tx_seqno);
      ack_segment->ackno = htonl(state->tx_ackno);
      ack_segment->len = htons(sizeof(ctcp_segment_t));
      ack_segment->window = htons(state->recv_window);
      ack_segment->flags = htonl(ACK);
      ack_segment->cksum = 0;
      ack_segment->cksum = cksum(ack_segment, ntohs(ack_segment->len));
      conn_send(state->conn, ack_segment, sizeof(ctcp_segment_t));
      free(ack_segment);
      if (state->fin_sent && state->fin_received)
      {
        state->waiting_close = true;
      }
    }
    /*Xu li khi nhan co FIN*/
    else if ((flags_received & FIN) == FIN) {

      /*FIN segment handle*/
      fprintf(stderr, "[DEBUG] Received FIN\n");
      state->fin_received = true;  
      state->tx_ackno = seqno_received + 1;      
      /*Output EOF to STDOUT*/
      conn_output(state->conn, NULL, 0);

      /*Send piggybacked ACK + FIN for FIN segment*/
      /*EOF day ra STDIN se tu xu li o ctcp_read()*/
      ctcp_segment_t *ack_segment = calloc(1, sizeof(ctcp_segment_t));
      ack_segment->seqno = htonl(state->tx_seqno);
      ack_segment->ackno = htonl(state->tx_ackno);
      ack_segment->len = htons((uint16_t)sizeof(ctcp_segment_t));
      ack_segment->flags = htonl(ACK | FIN);
      ack_segment->window = htons(state->recv_window);
      ack_segment->cksum = 0;
      ack_segment->cksum = cksum(ack_segment, ntohs(ack_segment->len));
      state->fin_sent = true;
      conn_send(state->conn, ack_segment, sizeof(ctcp_segment_t));
      free(ack_segment);
      fprintf(stderr, "[DEBUG] Sending piggyback ACK for FIN\n");
    }

    /*nhan duoc segment ACK*/
    else if ((flags_received & ACK) == ACK) {
    fprintf(stderr, "[DEBUG] Received ACK\n");

    /*Last ACK xac nhan cho FIN + ACK*/
    if (state->fin_sent && state->fin_received) {
      if (ackno_received == state->tx_seqno) {
        fprintf(stderr, "[DEBUG] Received ACK for FIN\n");
        ctcp_destroy(state);                              /*dong ket noi*/
      }
    } 

    /*xu li ACK*/
    if (ackno_received > state->last_ackno) {
        state->unacked_len -= (ackno_received - state->last_ackno);
        state->last_ackno = ackno_received;

        fprintf(stderr, "[DEBUG] tx_seqno: %u, last_ackno: %u\n", state->tx_seqno, state->last_ackno);
        fprintf(stderr, "[DEBUG] Received ACK\n");

        if (state->tx_seqno == state->last_ackno) {
            state->rx_ackno = state->last_ackno;
            state->ack_waitting = false;
        
        /*remove segment da luu truoc do khi du ACK*/
        ll_node_t *node = ll_front(state->segments);  
        if (node != NULL) {
           free(node->object);          // giải phóng segment đã gửi
           ll_remove(state->segments, node);
        }
        }

        
    }

    /*segment toi la data*/
    free(segment_received);
    }
    if (len_received > sizeof(ctcp_segment_t)) {

      /*kiem tra bo dem stdout*/
      state->space_available = conn_bufspace(state->conn);
      if (state->space_available < (len_received - sizeof(ctcp_segment_t)))
      {
        fprintf(stderr, "[DEBUG] No space STDOUT available\n");
        return;  /*drop neu stdout khong du cho trong*/
      }


      /*Xu li Duplicate segment, discard it*/
      if (seqno_received < state->rx_seqno) {
        
        fprintf(stderr, "[DEBUG] Duplicate segment received, discarding\n");

        /*chi phan hoi ACK, drop goi tin*/
        ctcp_segment_t *ack_segment = calloc(1, sizeof(ctcp_segment_t));
        ack_segment->seqno = htonl(state->tx_seqno);
        ack_segment->ackno = htonl(state->tx_ackno);
        ack_segment->len = htons((uint16_t)sizeof(ctcp_segment_t));
        ack_segment->flags = htonl(ACK);
        ack_segment->window = htons(state->recv_window);
        ack_segment->cksum = 0;
        ack_segment->cksum = cksum(ack_segment, ntohs(ack_segment->len));
        conn_send(state->conn, ack_segment, sizeof(ctcp_segment_t));
      }
      else
      {
      /*Output data to STDOUT*/
      conn_output(state->conn, data_received, len_received - sizeof(ctcp_segment_t));
      fprintf(stderr, "[DEBUG] STDOUT OK\n");
      state->tx_ackno = state->tx_ackno + len_received - sizeof(ctcp_segment_t);
      state->rx_seqno = state->rx_seqno + len_received - sizeof(ctcp_segment_t);

      /*Gui lai phan hoi ACK*/
      fprintf(stderr, "[DEBUG] Sending ACK for data\n");
      ctcp_segment_t *ack_segment = calloc(1, sizeof(ctcp_segment_t));
      ack_segment->seqno = htonl(state->tx_seqno);
      ack_segment->ackno = htonl(state->tx_ackno);
      ack_segment->len = htons((uint16_t)sizeof(ctcp_segment_t));
      ack_segment->flags = htonl(ACK);
      ack_segment->window = htons(conn_bufspace(state->conn));
      ack_segment->cksum = 0;
      ack_segment->cksum = cksum(ack_segment, ntohs(ack_segment->len));

      conn_send(state->conn, ack_segment, sizeof(ctcp_segment_t));
      free(ack_segment);
      }

      }
      
    }
}

void ctcp_output(ctcp_state_t *state) {
  /* FIXME */
  /*chi can khi lab2*/
}

void ctcp_timer() {
  /*goi theo timer*/
  /* FIXME */
  static int count_timer = 0;
  static int count_timedown = 0;
  ctcp_state_t *state = state_list;


  while (state) {

  if (state->ack_waitting)   /*chi khi doi timeout*/
  {
  ll_node_t *node = ll_front(state->segments);
  ctcp_segment_t *segment = node->object; 
  if (segment) {
  if ((current_time() - state->last_time_send>= state->rt_timeout)) { /*qua thoi gian timeout*/
    fprintf(stderr, "[DEBUG] Timer expired, retransmitting segment\n");
    /*Retransmit the first unacknowledged segment*/
      if (count_timer < MAX_RETRANSMIT) {           /*retransmit toi da 5 lan*/
        conn_send(state->conn, segment, ntohs(segment->len));
        count_timer++;
        state->rt_timeout = state->rt_timeout * 2; /*gap doi timeout moi lan truyen lai*/
        state->last_time_send = current_time();
      }
      else {         /*qua luot retransmit dong ket noi*/
        fprintf(stderr, "[DEBUG] Retransmission limit reached, destroying connection\n");
        ctcp_destroy(state);
        return;
      }
    }
  }
  }
  if (state->waiting_close)
  {
    if (count_timedown < 10) {           /*cho teardown*/
        count_timedown++;
      }
      else {         /*qua luot retransmit dong ket noi*/
        ctcp_destroy(state);
        return;
      }
  }
  state = state->next;
}
}

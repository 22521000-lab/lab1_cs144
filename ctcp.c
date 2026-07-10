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

#define MAX_RETRANSMIT 5            /* Gui lai goi tin toi da 5 lan */
#define MAX_SEGMENT_LIFE_TIME 2000  /* 2s */



/**
 * Vi sliding window can quan li nhieu segment cung luc, nen moi segment can co bo quan li time va cac trang thai rieng
 * Them cac truong thoi gian va quan li trang thai rieng cho moi segment
 */
typedef struct ctcp_segment_node {
  bool ack_waitting;                 /* segment do co cho ack khong */
  uint32_t last_time_send;           /* time gui segment, bat dau tinh timeout */
  uint32_t segment_rt_timeout;       /* timeout rieng cua moi segment dung cho qua trinh cap nhat timeout sau retransmit */
  uint16_t retransmit_count;         /* bien dem so lan retransmit cho moi segment */      
  uint16_t type;                     /* 0 data, 1 FIN, 2 ACK, 3 ACK + FIN */
  ctcp_segment_t segment;
}ctcp_segment_node_t;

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
  linked_list_t *ll_window_tx;  /* Linked list of segments gui (sliding wwindow gui) */
  linked_list_t *ll_window_rx;  /* Linked list of segments nhan */

  /* FIXME: Add other needed fields. */

  /*state cua segment gui*/
  uint32_t tx_seqno;            /* so thu tu sequence gui tiep theo */
  uint32_t tx_ackno;            /* so cumulative ack xac nhan du lieu cho ben gui */
  size_t unacked_len;           /* kich thuoc du lieu chua duoc ack */

  /*state cua segment nhan*/
  uint32_t rx_seqno;            /* so thu tu sequence da nhan */
  uint32_t rx_ackno;            /* so cumulative ack nhan duoc */
  uint32_t last_ackno;          /* ack cuoi cung nhan duoc */

  /*window size*/
  uint16_t recv_window;         /* kich thuoc cua receive window */
  uint16_t send_window;         /* kich thuoc cua send window */

  /*cac trang thai can xu li*/
  bool eof_sent;                /* EOF segment da duoc gui */
  bool fin_sent;                /* FIN segment da duoc gui */
  bool fin_received;            /* FIN segment da duoc nhan */

  /*Dem thoi gian timeout*/
  uint32_t timer;               /* timer goi ham ctcp_timer duoc cfg san */
  uint32_t rt_timeout;          /* default retransmission timeout */

  size_t space_available;       /*STDOUT con du cho trong cho output khong*/

  bool waiting_close;           /*client -> state time_wait to close connection */
  u_int16_t count_timedown; /* conut to teardown*/

};

/**
 * Linked list of connection states. Go through this in ctcp_timer() to
 * resubmit segments and tear down connections.
 */
static ctcp_state_t *state_list;

/* FIXME: Feel free to add as many helper functions as needed. Don't repeat
          code! Helper functions make the code clearer and cleaner. */

/**
 * In thong tin ve ket noi
 */
void debug_printf_infor_state(ctcp_state_t *state) {
  fprintf(stderr, "[********** INFORMATION CONNECTION STATE **********]\n");
  fprintf(stderr, "Max size of segment %d\n", MAX_SEG_DATA_SIZE);
  fprintf(stderr, "Size of sliding window %d\n", state->recv_window);
  fprintf(stderr, "Time to call ctcp_timer %d\n", state->timer);
  fprintf(stderr, "first timeout default %d\n", state->rt_timeout);
  fprintf(stderr, "[********** ============================= *********]\n");
}

/**
 * in thong tin ca truong cua segment */          
void debug_printf_infor_segment(ctcp_segment_node_t * segment_node) {
  fprintf(stderr, "[********** SEGMENT **********]\n");
  fprintf(stderr, "seq=%u\n", ntohl(segment_node->segment.seqno));
  fprintf(stderr, "ack=%u\n", ntohl(segment_node->segment.ackno));
  fprintf(stderr, "len=%u\n", ntohs(segment_node->segment.len));
  fprintf(stderr, "flags=%02x\n", ntohl(segment_node->segment.flags));
  fprintf(stderr, "window=%u\n", ntohs(segment_node->segment.window));
  fprintf(stderr, "cksum=%04x\n", segment_node->segment.cksum);
  fprintf(stderr, "[ Retransmit control....]\n");
  fprintf(stderr, "timeout segment=%u\n", segment_node->segment_rt_timeout);
  fprintf(stderr, "time send=%u\n", segment_node->last_time_send);
  fprintf(stderr, "retransmit count =%u\n", segment_node->retransmit_count);
  fprintf(stderr, "[**********   END   **********]\n");
}

/**
 * Gui segment trong linklist theo sliding wwindow
 */
void ctcp_transmit_segment(ctcp_state_t *state) {
  int bytes_sent = 0;

  /* danh sach trong return */
  if (ll_length(state->ll_window_tx) == 0)   
      return;


  ll_node_t *current_node = ll_front(state->ll_window_tx);    /* lay segment dau tien trong danh sach */
  uint16_t last_byte_window = 0;                              /* byte cuoi cung ben phai cua so co the gui */

  /*    |           window size 3000            |     */
  /*....|seq 100---------------------seq 2800...| byte 3100 */
  /*..................................len 300 byte..........*/

  if (current_node == NULL)
      return;
  while (current_node != NULL)  /* duyet cac segment trong ll*/
  {
      ctcp_segment_node_t *segment_node = (ctcp_segment_node_t*)current_node->object; /* lay segment_node trong danh sach ra */

      last_byte_window = state->last_ackno + state->send_window; /* tinh byte cuoi cung co the gui cua cua so*/

      /* tinh byte cuoi cung cua segment do */
      uint16_t right_byte_segment = ntohl(segment_node->segment.seqno) + (ntohs(segment_node->segment.len)- sizeof(ctcp_segment_t));


      if (right_byte_segment > last_byte_window) /* segment tran cua so return */
            return;

      /* cac segment trong sliding window*/
      if (segment_node->retransmit_count == 0) {  /* segment chua gui lan nao */

        /* Data segment */
        if (segment_node->type == 0) {   
          segment_node->segment.ackno = htonl(state->tx_ackno);       /* cap nhat lai ackno vi gui nhan 2 chieu */
          segment_node->segment.cksum = cksum(&segment_node->segment, ntohs(segment_node->segment.len)); /*tinh checksum*/

          /* gui segment */
          bytes_sent = conn_send(state->conn, &segment_node->segment, ntohs(segment_node->segment.len));
          
          
          if (bytes_sent > 0) {  
            fprintf(stderr, "[DEBUG] SEGMENT DATA SENT *******\n");                                          /* conn_send() khong loi */
            segment_node->retransmit_count = 1;                            /* cap nhat so lan gui len 1 */
            state->unacked_len += bytes_sent - sizeof(ctcp_segment_t);     /* tinh so bytes chua ack*/
            segment_node->ack_waitting = true;                             /* cap nhat trang thai segment dang cho ack*/
            segment_node->last_time_send = current_time();                 /*bat dau tinh thoi gian timeout cho segment */
            debug_printf_infor_segment(segment_node);            /* in thong tin segment */
          }
          else {  /*Error sending segment*/   
            fprintf(stderr, "[DEBUG] Can't send segment\n");
          }
        }

        /* FIN segment */
        else if (segment_node->type == 1){
          segment_node->segment.ackno = htonl(state->tx_ackno);        /* cap nhat lai ackno vi gui nhan 2 chieu */
          segment_node->segment.cksum = cksum(&segment_node->segment, ntohs(segment_node->segment.len));

          /* gui FIN segment */
          bytes_sent = conn_send(state->conn, &segment_node->segment, ntohs(segment_node->segment.len));
          
          if (bytes_sent > 0) {       
            fprintf(stderr, "[DEBUG] SEGMENT FIN SENT *******\n");                                 /* conn_send() khong loi */
            segment_node->retransmit_count =1;                        /* cap nhat so lan gui len 1 */
            state->fin_sent = true;                                   /* cap nhat trang thai ket noi da gui FIN*/
            state->unacked_len += 1;                                  /* them 1 cho segment FIN chua ACK*/
            segment_node->ack_waitting = true;                        /* cap nhat trang thai segment dang cho ack*/
            segment_node->last_time_send = current_time();            /*bat dau tinh thoi gian timeout cho goi tin*/
            debug_printf_infor_segment(segment_node);       /* in thong tin segment */
          }
        }

        /* FIN + ACK piggyback segment*/
        /* ACK se khong giu segment trong sliding window*/
        /* nhung piggyback segment co FIn nen van tinh 1 seqno*/
        else {
          segment_node->segment.ackno = htonl(state->tx_ackno);        /*gan cACK can tra ve cho ben gui*/
          segment_node->segment.cksum = cksum(&segment_node->segment, ntohs(segment_node->segment.len));

          /* gui segment */
          bytes_sent = conn_send(state->conn, &segment_node->segment, ntohs(segment_node->segment.len));
          if (bytes_sent > 0) {     
            /* xu li nhu FIN */
            fprintf(stderr, "[DEBUG] SEGMENT FIN + ACK SENT *******\n"); 
            state->fin_sent = true;
            state->unacked_len += bytes_sent - sizeof(ctcp_segment_t);
            segment_node->retransmit_count = 1;
            segment_node->ack_waitting = true;
            segment_node->last_time_send = current_time();         /*bat dau tinh thoi gian timeout cho goi tin*/
            debug_printf_infor_segment(segment_node);
          }
      }
      }

      /* goi tin drop, mat ack, timeout gui lai, dem so lan retransmit*/
      else {

        /* segment o trang thai cho ack  va qua timeout hien tai*/
        if (current_time() - segment_node->last_time_send > segment_node->segment_rt_timeout && segment_node->ack_waitting == true)
        {
          fprintf(stderr, "retransmit segment send\n");

          if (segment_node->retransmit_count < MAX_RETRANSMIT) {                       /* chua qua gioi han gui lai */
            segment_node->segment.ackno = htonl(state->tx_ackno);    
            segment_node->segment.cksum = 0;
            segment_node->segment.cksum = cksum(&segment_node->segment, ntohs(segment_node->segment.len));
            conn_send (state->conn, &segment_node->segment, ntohs(segment_node->segment.len));    /* gui lai segment*/

            fprintf(stderr, "[DEBUG] SEGMENT RETRANSMIT *******\n"); 
            segment_node->retransmit_count++;                                                     /* tang so lan gui lai*/
            segment_node->segment_rt_timeout = segment_node->segment_rt_timeout * 2;              /* tinh timeout moi cho segment*/
            segment_node->last_time_send = current_time();                                        /* dat lai thoi gian gui goi tin*/
            debug_printf_infor_segment(segment_node);
          }
          else {                                                                       /* qua so lan gui lai huy ket noi */
            fprintf(stderr, "[DEBUG] Retransmission limit reached, destroying connection\n");
            ctcp_destroy(state);
            return;
          }
          
        }   
      }
      current_node = current_node->next;
  }

}
void ctcp_transmit_ack(ctcp_state_t *state) {
  ctcp_segment_node_t *segment_node;
  segment_node = calloc(1, sizeof(ctcp_segment_node_t));
  segment_node->segment.seqno = htonl(state->tx_seqno);
  segment_node->segment.ackno = htonl(state->tx_ackno);
  segment_node->segment.len = htons(sizeof(ctcp_segment_t));
  segment_node->segment.flags = htonl(ACK); 
  segment_node->segment.window = htons(state->recv_window);
  segment_node->segment.cksum = 0;
  segment_node->segment.cksum = cksum(&segment_node->segment, ntohs(segment_node->segment.len));
  segment_node->type = 2;
  conn_send (state->conn, &segment_node->segment, ntohs(segment_node->segment.len));
  fprintf(stderr, "[DEBUG] SEGMENT ACK SENT*******\n"); 
  debug_printf_infor_segment(segment_node);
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

  state->ll_window_tx = ll_create();     /* Tao danh sach luu tru cac segment gui (sliding window gui) */
  state->ll_window_rx = ll_create();     /* Tao danh sach luu tru cac segment nhan cho dui len STDOUT */


  /* Khoi tao cac truong */
  state->tx_seqno = 1;                   /* theo de thi stt cac sequence bat dau bang 1 */
  state->rx_seqno = 1;
  state->tx_ackno = 1;
  state->rx_ackno = 1;
  state->last_ackno = 1;
  state->unacked_len = 0; 

  /* cac truong khoi tao theo cfg */
  state->recv_window = cfg->recv_window;
  state->send_window = cfg->send_window;
  state->timer = cfg->timer;
  state->rt_timeout = cfg->rt_timeout;

  /* cac trang thai */
  state->eof_sent = false;
  state->fin_sent = false;
  state->fin_received = false;

  state->space_available = 0;
  state->waiting_close = false;
  state->count_timedown = 0;

  /*in vai information*/
  debug_printf_infor_state(state);
  return state;
}

void ctcp_destroy(ctcp_state_t *state) {
  /* Update linked list. */
  if (state->next)
    state->next->prev = state->prev;

  *state->prev = state->next;
  conn_remove(state->conn);

  /* FIXME: Do any other cleanup here. */

  unsigned int len, i;

	/* Free linklist segment gui */
	len = ll_length(state->ll_window_tx);
	for (i = 0; i < len; i++){
		ll_node_t* node = ll_front(state->ll_window_tx);
		free(node->object);
		ll_remove(state->ll_window_tx, node);
	}
	ll_destroy(state->ll_window_tx);

	/* Free linklist segmen nhan */
	len = ll_length(state->ll_window_rx);
	for (i = 0; i < len; i++){
		ll_node_t* node = ll_front(state->ll_window_rx);
		free(node->object);
		ll_remove(state->ll_window_rx, node);
	}
	ll_destroy(state->ll_window_rx);


  free(state);
  end_client();
}

void ctcp_read(ctcp_state_t *state) {
  /* FIXME */

  /* Ham se duoc tu dong goi khi co du lieu tu STDIN */
  /* Dong cac byte du lieu thanh cac segment */
  /* Luu cac segment vao link list va gui khi window size con trong */
  int bytes_read = 0;
  char buffer[MAX_SEG_DATA_SIZE];


  /* Da nhan EOF va gui FIN khong gui du lieu moi */
  if (state->fin_sent) {
    fprintf(stderr, "[DEBUG] FIN already sent, cannot send new data\n");
    return;
  }

  /* Create a segment node */ 
  ctcp_segment_node_t *segment_node; 
  
  while ((bytes_read = conn_input(state->conn, buffer, MAX_SEG_DATA_SIZE)) > 0) {/* Doc du lieu tu STDIN */
    fprintf(stderr, "[DEBUG] STDIN have data\n");

    /* data segment */
    segment_node = calloc(1, sizeof(ctcp_segment_node_t) + bytes_read);
    segment_node->segment.seqno = htonl(state->tx_seqno);
    segment_node->segment.len = htons((uint16_t)(sizeof(ctcp_segment_t) + bytes_read));
    segment_node->segment.flags = htonl(ACK);                /* data segment cung phai dung co ACK khong FAIL tesstcase -.- */
    segment_node->segment.window = htons(state->recv_window);
    memcpy(segment_node->segment.data, buffer, bytes_read);
    segment_node->segment.cksum = 0;

    /*config control segment*/
    segment_node->type = 0;                                  /*data segment*/
    segment_node->ack_waitting = false;                      /* chua send nen van set la false*/
    segment_node->retransmit_count = 0;                      /* segment se duoc gui lan dau */
    segment_node->segment_rt_timeout = state->rt_timeout;    /* default timeout lan dau cho segment */

    /* Storage the segment vao linklist segment */
    ll_add(state->ll_window_tx, segment_node);
    state->tx_seqno += bytes_read;                            /* tang seqno theo so bytes du lieu gui */
  }
  if (bytes_read == -1) {   /* Doc duoc EOF tu STDIN */
    fprintf(stderr, "[DEBUG] STDIN EOF received\n");
    
    /* Create FIN segment */
    segment_node = calloc(1, sizeof(ctcp_segment_node_t));
    segment_node->segment.seqno = htonl(state->tx_seqno);
    segment_node->segment.len = htons(sizeof(ctcp_segment_t));
    segment_node->segment.flags = htonl(FIN);
    segment_node->segment.window = htons(state->recv_window);
    segment_node->segment.cksum = 0;

    /* config control FIN segment */
    segment_node->type = 1;                                   /* FIN segment*/  
    segment_node->ack_waitting = false;                       /* chua send nen van set la false*/
    segment_node->retransmit_count = 0;                       /* FIN segment se duoc gui lan dau */
    segment_node->segment_rt_timeout = state->rt_timeout;     /* default timeout lan dau cho FIN segment */

    /* Storage the segment vao linklist segment */
    ll_add(state->ll_window_tx, segment_node);
    state->tx_seqno += 1;                                      /* tang seqno len 1*/
  }
  else {  /* loi khong doc duoc du lieu tu STDIN */
    /* No data to read */
    fprintf(stderr, "[DEBUG] No input to read\n");
  }
  ctcp_transmit_segment(state);                                 /* Goi ham gui cac segment theo sliding window*/
}

void ctcp_receive(ctcp_state_t *state, ctcp_segment_t *segment, size_t len) {
  /*Ham se tu dong goi khi co segment toi*/
  
  /* FIXME */
  if (state == NULL || segment == NULL) {
    return;
  }

  fprintf(stderr, "[DEBUG] Received segment =============================\n");

  /*Xu li truncated segment*/
  if (ntohs(segment->len) > len) {  /*Kich thuoc thuc te nhan duoc < kich thuoc khai bao trong header*/
    fprintf(stderr, "[DEBUG] Truncated segment [.........] Drop\n");
    free(segment);
    return;                         /*drop goi tin*/        
  }

  /* luu lai cac truong theo host byte cho de sai */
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

    /*FIN handle teardown */
      if (state->waiting_close) {
        state->count_timedown = 0;
      }

      /* -> FIN*/
      /*<- FIN + ACK*/
      /*-> ACK -> teardown server*/
    /*Xu li goi tin nhan duoc la piggybacked ACK + FIN*/
    if ((flags_received & (ACK | FIN)) == (ACK | FIN)) {
      fprintf(stderr, "[DEBUG] Received piggybacked ACK + FIN\n");

      /* dang time_wait ma nhan ACK + FIN -> mat ACK*/
      /* gui lai ACK dat lai time teardown */
      if (state->waiting_close) {
        state->count_timedown = 0;
      }

      /* Xu li ACK */
      if (ackno_received > state->last_ackno) {                     /* ackno nhan duoc > ack cuoi cung nhan duoc truoc do */          
        state->unacked_len -= (ackno_received - state->last_ackno); /* tinh lai kich thuoc goi tin chua ACK */
        state->last_ackno = ackno_received;                         /* cap nhat ack cuoi cung nhan duoc, dich sliding window */
      }                    

        /* duyet list cac segment gui*/
        if (ll_length(state->ll_window_tx) == 0)                     
          return;
        ll_node_t *current_node = ll_front(state->ll_window_tx);
        ll_node_t *ptr_next;
        if (current_node == NULL)
        return;
        while (current_node != NULL) { 
          ctcp_segment_node_t *segment_node = (ctcp_segment_node_t*)current_node->object;
          uint32_t last_byte = ntohl(segment_node->segment.seqno) + ntohs(segment_node->segment.len) - sizeof(ctcp_segment_t);
          ptr_next = current_node->next;

          /* cap nhat lai trang thai cho cac segment da nhan duoc ack*/
          if (last_byte <= state->last_ackno) {      /* toan bo cac byte cua segment do da duoc ack*/
            segment_node->ack_waitting = false;      /* khong cho ack nua, de khong retransmit */
            if (segment_node->type == 1 )            /* neu segment gui la FIN va nhan duoc FIN + ACK phan hoi */
            {
              state->fin_received = true;            /* nhan FIN phan hoi */
              state->tx_ackno +=1;                   /* tra ACk cho FIN */
              ctcp_transmit_ack(state);

              /* client*/
              /* -> FIN : FIN sent*/
              /* <- FIN + ACK from server*/
              /* -> ACK -> time_wait -> teardown connection*/
              if (state->fin_sent && state->fin_received)   
              {
                state->waiting_close = true;   /* chuyen qua time_wait*/
              }
            }

            /* bo nhung segment da ACK roi ra khoi ll*/
            ll_remove(state->ll_window_tx, current_node);
            free(segment_node);
          }
          current_node = ptr_next;      
       }
      }

    /* Xu li goi tin nhan duoc la FIN*/
    else if ((flags_received & FIN) == FIN) {

      /*FIN segment handle*/
      fprintf(stderr, "[DEBUG] Received FIN\n");
       
      /* tao node luu segment FIN nhan duoc vao ll nhan*/
      ctcp_segment_node_t *segment_node;
      segment_node = calloc(1, sizeof(ctcp_segment_node_t));
      segment_node->segment = *segment;
      segment_node->type = 1;

      ll_add(state->ll_window_rx, segment_node);

      state->fin_received = true;                 /* cap nhat trang thai da nhan FIN */
      state->tx_ackno = seqno_received + 1;       /* tang ack can tra */

      ctcp_output(state);                          /* xuat ra STDOUT */


      /* Tao piggybacked ACK + FIN for FIN segment */
      ctcp_segment_node_t *segment_piggyback;
      segment_piggyback = calloc(1, sizeof(ctcp_segment_node_t));
      segment_piggyback->segment.seqno = htonl(state->tx_seqno);
      segment_piggyback->segment.len = htons(sizeof(ctcp_segment_t));
      segment_piggyback->segment.flags = htonl(FIN | ACK);
      segment_piggyback->segment.window = htons(state->recv_window);
      segment_piggyback->segment.cksum = 0;
      segment_piggyback->type = 3;
      segment_piggyback->ack_waitting = false;
      segment_piggyback->retransmit_count = 0;
      segment_piggyback->segment_rt_timeout = state->rt_timeout;

      /* Storage the ACK + FIN segment vao linklist segment */
      ll_add(state->ll_window_tx, segment_piggyback);
      state->tx_seqno += 1;
      ctcp_transmit_segment(state);  /* gui cac segment khi sliding window trong*/
    }
    else if ((flags_received & ACK) == ACK) {
    fprintf(stderr, "[DEBUG] Received ACK\n");
    if (len_received > sizeof(ctcp_segment_t)) {
        fprintf(stderr, "[DEBUG] Received data\n");

        /* Duplicate goi tin*/
        if (seqno_received < state->rx_seqno) {
        fprintf(stderr, "[DEBUG] Duplicate segment received, discarding\n");
        /*chi phan hoi ACK, drop goi tin*/
        ctcp_transmit_ack(state);
        }
        else
        {
          /* Data binh thuong */
          /* Handle data nhan */
          state->tx_ackno = state->tx_ackno + len_received - sizeof(ctcp_segment_t); /* tang so byte cACK can phan hoi*/
          state->rx_seqno = state->rx_seqno + len_received - sizeof(ctcp_segment_t); /* luu lai seqno cua goi tin da nhan duoc*/

          /* tao node luu lai segment vao ll nhan*/
          ctcp_segment_node_t *segment_node;
          segment_node = calloc(1, sizeof(ctcp_segment_node_t) + len_received - sizeof(ctcp_segment_t));
          segment_node->segment = *segment;
          memcpy(segment_node->segment.data, data_received, ntohs(segment_node->segment.len) - sizeof(ctcp_segment_t));
          segment_node->type = 0;
          ll_add(state->ll_window_rx, segment_node);

          /* Gui ra STDOUT */
          ctcp_output(state);

          /*Gui lai phan hoi ACK*/
          ctcp_transmit_ack(state);
        }
      }


    /* handle ACK received*/
    if (ackno_received > state->last_ackno) {                       /*ackno nhan duoc > ack cuoi cung nhan duoc truoc do*/          
        state->unacked_len -= (ackno_received - state->last_ackno); /*tinh lai kich thuoc goi tin chua ACK*/
        state->last_ackno = ackno_received;                         /*cap nhat ack cuoi cung nhan duoc*/
      }                    
        ll_node_t *current_node = ll_front(state->ll_window_tx);
        ll_node_t *ptr_next;
        if (current_node == NULL)
        return;

        /* duyet cac segment trong ll gui*/
        while (current_node != NULL) {
          ctcp_segment_node_t *segment_node = (ctcp_segment_node_t*)current_node->object;
          uint32_t last_byte = ntohl(segment_node->segment.seqno) + ntohs(segment_node->segment.len) - sizeof(ctcp_segment_t);
          ptr_next = current_node->next;


          if (last_byte <= state->last_ackno) {                      /* segment nhan du byte ACk chua */
            segment_node->ack_waitting = false;                      /* nhan ACK roi thi khong cho nua */
            if (segment_node->type == 3) {                           /* neu la ACk cho piggyback ACK + FIN cua serrver*/
              if (state->fin_sent && state->fin_received) {
                if (ackno_received == state->tx_seqno) {             /* da nhan du va truyen het du lieu*/
                  fprintf(stderr, "[DEBUG] Received ACK for FIN + ACK\n");
                  ctcp_destroy(state);                                        /*dong ket noi server*/
                }
              }                             
            }

            ll_remove(state->ll_window_tx, current_node);            /* remove cac segment da nhan ack khoi ll */
            free(segment_node);
          }
          current_node = ptr_next; 
        }
      }
}
}

void ctcp_output(ctcp_state_t *state)  {
  /* FIXME */

  ll_node_t *current_node = ll_front(state->ll_window_rx);
  ll_node_t *ptr_next;
  if (current_node == NULL)
    return;
  while (current_node != NULL) {   /* duyet cac segment duoc dua vao ll nhan*/
    ctcp_segment_node_t *segment_node = (ctcp_segment_node_t *) current_node->object;
    ptr_next = current_node->next;

    /*neu no la mot segment FIN*/
    if (segment_node->type == 1) {
      conn_output(state->conn, segment_node->segment.data, 0); /* EOF to STDOUT */
    }

    /* segmen chua data*/
    else {    

      /* neu qua kich thuoc STDOUT trong return*/
      if ((ntohs(segment_node->segment.len) - sizeof(ctcp_segment_t )) > conn_bufspace(state->conn)) {
        return;
      }
      
      /* output ra STDOUT*/
      conn_output(state->conn, segment_node->segment.data,ntohs(segment_node->segment.len) - sizeof(ctcp_segment_t));
      fprintf(stderr, "[DEBUG] STDOUT OK\n");
    }

    /* remove segment da doc*/
    ll_remove(state->ll_window_rx, current_node);
    current_node = ptr_next;
    
  }
}

void ctcp_timer() {
  /*goi theo timer*/
  /* FIXME */
  ctcp_state_t *state = state_list;
  if (state ==  NULL)
		return;
  while (state) {
    ctcp_transmit_segment(state);   /* moi lan timer goi gui segment de xu li segment chua gui va timeout cac segment neu co*/
    

  /* neu time_wait khi FIN handshake o client cho dong ket noi*/
  if (state->waiting_close)
  {
    if (state->count_timedown < ((MAX_SEGMENT_LIFE_TIME*2) / state->timer)) {           /*cho teardown*/
        state->count_timedown++;
      }
      else {                                                                     /* het thoi gian cho teardown*/
        ctcp_destroy(state);
        return;
      }
  }
  state = state->next;
}
}


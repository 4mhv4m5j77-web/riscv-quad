// ring_msg.vh - the layout of a ring message.
//
// Every message is a single flit:
//
//   { src[1:0], dest[1:0], opaque[7:0], payload[P_PAYLOAD-1:0] }
//
//   src      the node that sent it; nothing reads this
//   dest     the node it is going to; the only field a router looks at
//   opaque   on the request rings, the node to send the response to; 0 on the response rings
//   payload  the width differs from network to network
`ifndef RING_MSG_VH
`define RING_MSG_VH
`define RING_SRC_W     2
`define RING_DEST_W    2
`define RING_OPAQUE_W  8
`define RING_HDR_W     (`RING_SRC_W + `RING_DEST_W + `RING_OPAQUE_W)   // = 12
// first bit of each field, counted from the top of the payload
`define RING_OPAQUE_OFF 0
`define RING_DEST_OFF   (`RING_OPAQUE_W)                              // = 8
`define RING_SRC_OFF    (`RING_OPAQUE_W + `RING_DEST_W)               // = 10
`endif

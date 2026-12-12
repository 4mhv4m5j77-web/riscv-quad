// Real core and instruction cache with independent request and response holds.
`timescale 1ns/1ps
module core_cache_tb(
 input wire clk, rst, block_req, block_resp,
 output wire iqv, iqr, irv, irr, redirect, accept_wrong, resp_wrong,
 output wire [31:0] ia, fpc, scratch,
 output wire fpend, fdrop, locked,
 output wire [3:0] cache_state,
 output wire mqv, mqwe, mrr,
 output wire [27:0] ma,
 input wire mqr, mrv,
 input wire [127:0] mdata,
 output wire dqv, drr,
 output wire [5:0] dop,
 output wire [31:0] da, dw,
 input wire drv,
 output wire cv, cw,
 output wire [31:0] pc, inst, wd,
 output wire [4:0] rd
);
 wire cqv, cqr, crv, crr;
 wire [31:0] crdata;
 wire [3:0] unused_strb;
 wire unused_periph;
 assign iqv=u_core.imem_req_val;
 assign ia=u_core.imem_req_addr;
 assign iqr=cqr && !block_req;
 assign cqv=iqv && !block_req;
 assign irv=crv && (!block_resp || redirect);
 assign crr=irr && (!block_resp || redirect);
 assign redirect=u_core.redirect_any;
 assign accept_wrong=u_core.accept_wrong;
 assign resp_wrong=u_core.resp_wrongpath;
 assign fpc=u_core.fpc_r;
 assign scratch=u_core.u_csr.mscratch_r;
 assign fpend=u_core.fpend_r;
 assign fdrop=u_core.fdrop_r;
 assign locked=u_core.lock_v_r;
 assign cache_state=u_ic.state;
 core u_core(.timer_irq(1'b0), .soft_irq(1'b0), .ext_irq(1'b0),
             .clk(clk),.rst(rst),
  .imem_req_val(),.imem_req_rdy(iqr),.imem_req_addr(),
  .imem_resp_val(irv),.imem_resp_rdy(irr),.imem_resp_data(crdata),
  .dmem_req_val(dqv),.dmem_req_rdy(1'b1),.dmem_req_op(dop),
  .dmem_req_addr(da),.dmem_req_wdata(dw),.dmem_req_wstrb(unused_strb),
  .dmem_req_periph(unused_periph),.dmem_resp_val(drv),.dmem_resp_rdy(drr),
  .dmem_resp_data(32'b0),.dmem_resp_sc_fail(1'b0),
  .commit_val(cv),.commit_pc(pc),.commit_inst(inst),.commit_wen(cw),
  .commit_waddr(rd),.commit_wdata(wd));
 cache u_ic(.clk(clk),.rst(rst),.req_val(cqv),.req_rdy(cqr),
  .req_op(6'b0),.req_addr(ia),.req_wdata(32'b0),.req_wstrb(4'b0),.req_hart(2'b0),
  .resp_val(crv),.resp_rdy(crr),.resp_rdata(crdata),.resp_sc_fail(),
  .mem_req_val(mqv),.mem_req_rdy(mqr),.mem_req_we(mqwe),.mem_req_addr(ma),
  .mem_req_wline(),.mem_resp_val(mrv),.mem_resp_rdy(mrr),.mem_resp_rline(mdata),
  .svc_val(),.svc_hart(),.svc_op(),.svc_addr(),.svc_data(),.svc_sc_success());
endmodule

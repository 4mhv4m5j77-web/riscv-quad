// Run the core on one-cycle RAM and record each retired instruction through the passing exit store.
module core_icarus;
    reg clk = 0, rst = 1;
    always #5 clk = ~clk;
    wire imem_req_val, imem_resp_rdy, dmem_req_val, dmem_resp_rdy, dmem_req_periph;
    wire [31:0] imem_req_addr, dmem_req_addr, dmem_req_wdata;
    wire [3:0] dmem_req_wstrb;
    wire [5:0] dmem_req_op;
    reg imem_resp_val = 0, dmem_resp_val = 0;
    reg [31:0] imem_resp_data, dmem_resp_data;
    wire imem_req_rdy = !imem_resp_val || imem_resp_rdy;
    wire dmem_req_rdy = !dmem_resp_val || dmem_resp_rdy;
    wire dmem_resp_sc_fail = 0;
    wire commit_val, commit_wen;
    wire [31:0] commit_pc, commit_inst, commit_wdata;
    wire [4:0] commit_waddr;
    core dut (.timer_irq(1'b0), .soft_irq(1'b0), .ext_irq(1'b0), .*);

    reg [31:0] mem [0:4095];
    reg [31:0] pass_pc;
    string image, trace;
    integer fd, i;
    reg exited = 0;
    initial begin
        if (!$value$plusargs("hex=%s", image) || !$value$plusargs("trace=%s", trace) ||
            !$value$plusargs("pass=%h", pass_pc)) $fatal(1, "missing argument");
        $readmemh(image, mem);
        fd = $fopen(trace, "w");
        if (!fd) $fatal(1, "cannot open trace");
        repeat (8) @(negedge clk);
        rst = 0;
        repeat (100000) @(posedge clk);
        $fatal(1, "core timed out");
    end

    always @(posedge clk) if (!rst) begin
        if (imem_req_rdy) begin
            imem_resp_val <= imem_req_val;
            if (imem_req_val) imem_resp_data <= mem[imem_req_addr >> 2];
        end
        if (dmem_req_rdy) begin
            dmem_resp_val <= dmem_req_val;
            if (dmem_req_val) begin
                if (dmem_req_addr == 32'hf0000108) begin
                    if ({dmem_req_op, dmem_req_wstrb, dmem_req_wdata} !== {6'd1, 4'hf, 32'd1})
                        $fatal(1, "program reported failure");
                    exited <= 1;
                end else if (dmem_req_addr >= 16384 || dmem_req_op > 1)
                    $fatal(1, "unexpected data request");
                else begin
                    dmem_resp_data <= mem[dmem_req_addr >> 2];
                    for (i = 0; i < 4; i = i + 1)
                        if (dmem_req_op == 1 && dmem_req_wstrb[i])
                            mem[dmem_req_addr >> 2][8*i+:8] <= dmem_req_wdata[8*i+:8];
                end
            end
        end
        if (commit_val) begin
            $fwrite(fd, "hart0 pc=0x%08x inst=0x%08x", commit_pc, commit_inst);
            if (commit_wen === 1)
                $fwrite(fd, " rd=x%0d val=0x%08x", commit_waddr, commit_wdata);
            else if (commit_wen !== 0) $fatal(1, "unknown register write enable");
            $fwrite(fd, "\n");
            if (commit_pc == pass_pc) begin
                if (!exited) $fatal(1, "missing exit store");
                $fclose(fd);
                $finish;
            end
        end
    end
endmodule

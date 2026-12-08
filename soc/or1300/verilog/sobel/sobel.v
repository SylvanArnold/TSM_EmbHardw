
module sobelFilter #(
    parameter [7:0] customInstructionId = 8'd0,
    parameter [31:0] threshold = 32'd0
)
(
    input wire        clock,
    input wire        reset,
    input wire        ciStart,
    input wire        ciCke,
    input wire [7:0]  ciN,
    input wire [31:0] ciValueA,
    input wire [31:0] ciValueB,

    output wire       ciDone,
    output wire [31:0] ciResult
);

    /*
     * Control signals
     */
    wire isMyCi = (ciN == customInstructionId)
                  ? ciStart & ciCke : 1'b0;

    reg [1:0] sobelStateReg, sobelNextStateReg;
    reg [1:0] pixelsReg [7:0]; // contain the two pixels rows that have to be stored in memory

    // Enumerate all sm states
    localparam [1:0] IDLE = 2'd0
    localparam [1:0] LOADED = 2'd1
    localparam [1:0] EXECUTE = 2'd2

    // define events
    wire resetOP = ciValueA[31] & isMyCi; // clean restart of sobel
    reg loadOP, sobelOP;

    // Define events
    wire resetOP = ciValueA[31] & isMyCi; // Clean restart of Sobel
    reg loadOP, sobelOP;
    reg sobelResult [31:0];

    always @(*) begin
        // Default values
        loadOP = 1'b0;
        sobelOP = 1'b0;
        if (isMyCi && !resetOP) begin
            case (sobelStateReg)
                IDLE: begin
                    loadOP = 1'b1;
                end
                LOADED: begin
                    sobelOP = 1'b1;
                end
            endcase
        end
    end

    always @(*) begin

        sobelResult = 32'd0;

        if (sobelOP) begin
            //TODO: compute sobel operation in a single clock cylce
        end
    end

    // CLocked logic for registers: state and stored pixels
    always @(posedge clock, posedge reset)
    begin
        if (reset or resetOP)
            sobelStateReg = IDLE;
        else
            case (sobelStateReg)
                IDLE:
                if (loadOP)
                    begin
                        // TODO: load pixels values in registers
                        sobelStateReg = LOADED;
                    end
                LOADED: sobelStateReg = IDLE;
            endcase
    end

    // single cycle CI here
    assign ciDone   = isMyCi;

    assign ciResult = isMyCi ? sobelResult : 32'd0;

endmodule

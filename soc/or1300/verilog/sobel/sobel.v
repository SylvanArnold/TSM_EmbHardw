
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

    // Enumerate all sm states
    localparam [0:0] IDLE   = 1'b0;
    localparam [0:0] LOADED = 1'b1;

    reg        sobelStateReg;
    reg [7:0]  pxReg [0:5]; // the two stored pixel columns/rows of the window

    //   bit 31 : reset  -> go back to IDLE
    //   bit 30 : reload -> load the 6
    wire resetFlag  = ciValueA[31];
    wire reloadFlag = ciValueA[30];

    // Define events
    wire resetOP = isMyCi &  resetFlag;                                   // clean restart of Sobel
    wire loadOP  = isMyCi & ~resetFlag &
                   (reloadFlag | (sobelStateReg == IDLE));               // load (or reload) first pixels
    wire sobelOP = isMyCi & ~resetFlag & ~reloadFlag &
                   (sobelStateReg == LOADED);                            // compute + slide window


    wire [7:0] A0 = ciValueA[7:0];
    wire [7:0] A1 = ciValueA[15:8];
    wire [7:0] A2 = ciValueA[23:16];
    wire [7:0] B0 = ciValueB[7:0];
    wire [7:0] B1 = ciValueB[15:8];
    wire [7:0] B2 = ciValueB[23:16];

    // State register
    always @(posedge clock, posedge reset)
    begin
        if (reset)
            sobelStateReg <= IDLE;
        else if (resetOP)
            sobelStateReg <= IDLE;
        else if (loadOP)
            sobelStateReg <= LOADED;
    end

    // Data registers
    always @(posedge clock)
    begin
        if (loadOP)
            begin
                // load 6 pixels values from A and B inputs
                pxReg[0] <= A0;
                pxReg[1] <= A1;
                pxReg[2] <= A2;
                pxReg[3] <= B0;
                pxReg[4] <= B1;
                pxReg[5] <= B2;
            end
        else if (sobelOP)
            begin
                // Sliding window
                pxReg[0] <= pxReg [3];
                pxReg[1] <= pxReg [4];
                pxReg[2] <= pxReg [5];
                pxReg[3] <= A0;
                pxReg[4] <= A1;
                pxReg[5] <= A2;
            end
    end



    /*
    Sobel filter calculation: pixels are organised like this:

    0  1  2
    3  4  5
    A0 A1 A2

    Kernel X:

    -1  0  1
    -2  0  2
    -1  0  1

    Kernel Y:

     1  2  1
     0  0  0
    -1 -2 -1

    */

    reg signed [31:0] sobelResult, Gx, Gy, AbsGx,AbsGy;

    always @(*) begin
        Gx    = -pxReg[0] + pxReg[2] - (pxReg[3]<<1) + (pxReg[5]<<1) - A0 + A2;
        Gy    =  pxReg[0] + (pxReg[1]<<1) + pxReg[2] - A0 - (A1<<1) - A2;
        AbsGx = (Gx < 0) ? -Gx : Gx;
        AbsGy = (Gy < 0) ? -Gy : Gy;
        sobelResult = 32'd0;
        if (sobelOP)
            sobelResult = ((AbsGx+AbsGy) > threshold)? 32'hFF : 0;
    end

    // single cycle CI here
    assign ciDone   = isMyCi;

    assign ciResult = isMyCi ? sobelResult : 32'd0;

endmodule

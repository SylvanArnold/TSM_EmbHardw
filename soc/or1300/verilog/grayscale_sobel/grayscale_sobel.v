
module grayscaleSobelFilter #(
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


    wire [15:0] pixels [0:2]; // the 3 input pixels
    wire [7:0] grayscale [0:2]; // the 3 grayscale pixels from input


/*
*   GRAYSCALE FROM INPUT
*/

    // get pixels from input, swap them properly
    assign pixels[0] = {ciValueA[7:0],   ciValueA[15:8]};
    assign pixels[1] = {ciValueB[23:16], ciValueB[31:24]};
    assign pixels[2] = {ciValueB[7:0],   ciValueB[15:8]};

    // 3 parallel grayscale compute units
    genvar i;

    generate
        for (i = 0; i < 3; i = i + 1) begin : grayscale_gen

            wire [4:0] R = pixels[i][15:11];
            wire [5:0] G = pixels[i][10:5];
            wire [4:0] B = pixels[i][4:0];

            wire [15:0] red_term =
                (R << 9) - (R << 6) - (R << 4);

            wire [15:0] green_term =
                (G << 10) - (G << 8)
                - (G << 5) - (G << 2);

            wire [15:0] blue_term =
                (B << 7) + (B << 4) + (B << 3);

            wire [15:0] grayscale_sum =
                red_term + green_term + blue_term;

            assign grayscale[i] = grayscale_sum[15:8];
        end
    endgenerate


/*
*  STATE MACHINE
*/

    // Enumerate all sm states
        // Enumerate all sm states
    localparam [1:0] IDLE       = 2'd0;
    localparam [1:0] LOADING    = 2'd1;
    localparam [1:0] LOADED     = 2'd2;

    reg[1:0]        sobelStateReg;

    reg [7:0]  pxReg [0:5]; // the two stored pixel columns/rows of the window (6 pixels)

    //   bit 31 : reset  -> go back to IDLE
    //   bit 30 : reload -> load the 6
    wire resetFlag  = ciValueA[31];
    wire loadFlag = ciValueA[30];

    // Define events
    wire resetOP = isMyCi &  resetFlag;                                   // clean restart of Sobel
    wire loadOP  = isMyCi & ~resetFlag &
                   ((loadFlag & sobelStateReg == IDLE) | (loadFlag & sobelStateReg == LOADED));               // load (or reload) first pixels
    wire loadDoneOP  = isMyCi & ~resetFlag &
                   (loadFlag & sobelStateReg == LOADING);               // load (or reload) first pixels
    wire sobelOP = isMyCi & ~resetFlag & ~loadFlag &
                   (sobelStateReg == LOADED);                            // compute + slide window


    // State register
    always @(posedge clock, posedge reset)
    begin
        if (reset)
            sobelStateReg <= IDLE;
        else if (resetOP)
            sobelStateReg <= IDLE;
        else if (loadOP)
            sobelStateReg <= LOADING;
        else if (loadDoneOP)
            sobelStateReg <= LOADED;
    end

    // Data registers
    always @(posedge clock)
    begin
        if (loadOP)
            begin
                // load 3 first pixels into registers
                pxReg[0] <= grayscale[0];
                pxReg[1] <= grayscale[1];
                pxReg[2] <= grayscale[2];
            end
        if (loadDoneOP)
            begin
                // load 3 Next pixels
                pxReg[3] <= grayscale[0];
                pxReg[4] <= grayscale[1];
                pxReg[5] <= grayscale[2];
            end
        else if (sobelOP)
            begin
                // Sliding window
                pxReg[0] <= pxReg [3];
                pxReg[1] <= pxReg [4];
                pxReg[2] <= pxReg [5];
                pxReg[3] <= grayscale[0];
                pxReg[4] <= grayscale[1];
                pxReg[5] <= grayscale[2];
            end
    end



/*
* SOBEL COMPUTE
*/

    /*
    Sobel filter calculation: pixels are organised like this:

    0  1  2
    3  4  5
  In0 In1 In2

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
        Gx    = -pxReg[0] + pxReg[2] - (pxReg[3]<<1) + (pxReg[5]<<1) - grayscale[0] + grayscale[2];
        Gy    =  pxReg[0] + (pxReg[1]<<1) + pxReg[2] - grayscale[0] - (grayscale[1]<<1) - grayscale[2];
        AbsGx = (Gx < 0) ? -Gx : Gx;
        AbsGy = (Gy < 0) ? -Gy : Gy;
        sobelResult = 32'd0;
        if (sobelOP)
            sobelResult = ((AbsGx+AbsGy) > threshold)? 32'hFF : 0;
    end


/*
* RESULT OUTPUT
*/

    // single cycle CI here
    assign ciDone   = isMyCi;

    assign ciResult = isMyCi ? sobelResult : 32'd0;

endmodule

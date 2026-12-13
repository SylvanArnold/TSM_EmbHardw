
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
    localparam [2:0] IDLE         = 3'd0;
    localparam [2:0] LOADING      = 3'd1;
    localparam [2:0] GRAYSCALE    = 3'd2;
    localparam [2:0] SOBEL        = 3'd3;

    reg[2:0]        sobelStateReg;

    reg [7:0]  pxReg [0:8]; // the 3x3 pixel matrix

    //   bit 31 : reset  -> go back to IDLE
    //   bit 30 : reload -> load pixels
    wire resetFlag  = ciValueA[31];
    wire loadFlag = ciValueA[30];

    // Define events
    wire resetOP = isMyCi &  resetFlag;                                   // clean restart of Sobel
    wire loadFirstOP = isMyCi & ~resetFlag & loadFlag &
                   (sobelStateReg == IDLE | sobelStateReg == GRAYSCALE);               // load (or reload) first pixels
    wire loadNextOP  = isMyCi & ~resetFlag &
                   (loadFlag & sobelStateReg == LOADING);               // load (or reload) first pixels
    wire grayscaleOP = isMyCi & ~resetFlag & ~loadFlag & (sobelStateReg == GRAYSCALE);
    wire sobelOP = (sobelStateReg == SOBEL);                            // compute + slide window


    // State register
    always @(posedge clock, posedge reset)
    begin
        if (reset)
            sobelStateReg <= IDLE;
        else if (resetOP)
            sobelStateReg <= IDLE;
        else if (loadFirstOP)
            sobelStateReg <= LOADING;
        else if (loadNextOP)
            sobelStateReg <= GRAYSCALE;
        else if (grayscaleOP)
            sobelStateReg <= SOBEL;
        else if (sobelOP)
            sobelStateReg <= GRAYSCALE;
    end

    // Data registers
    always @(posedge clock)
    begin
        if (loadFirstOP)
            begin
                // load 3 first pixels into registers
                pxReg[0] <= grayscale[0];
                pxReg[1] <= grayscale[1];
                pxReg[2] <= grayscale[2];
            end
        else if (loadNextOP)
            begin
                // load 3 Next pixels
                pxReg[3] <= grayscale[0];
                pxReg[4] <= grayscale[1];
                pxReg[5] <= grayscale[2];
            end
        else if (grayscaleOP)
            begin
                // convert input pixels to grayscale
                pxReg[6] <= grayscale[0];
                pxReg[7] <= grayscale[1];
                pxReg[8] <= grayscale[2];
            end
        else if (sobelOP)
            begin
                // Sliding window at the same time as the sobel op
                pxReg[0] <= pxReg [3];
                pxReg[1] <= pxReg [4];
                pxReg[2] <= pxReg [5];
                pxReg[3] <= pxReg[6];
                pxReg[4] <= pxReg[7];
                pxReg[5] <= pxReg[8];
            end
    end



/*
* SOBEL COMPUTE
*/

    /*
    Sobel filter calculation: pixels are organised like this:

    0  1  2
    3  4  5
    6  7  8

    Kernel X:

    -1  0  1
    -2  0  2
    -1  0  1

    Kernel Y:

     1  2  1
     0  0  0
    -1 -2 -1

    */

    /*
    Bit widths sized to the real ranges (8-bit pixels) to keep the carry chains short to reduce worth path length:
      positive / negative half of each kernel : max 4*255 = 1020 -> 10 bits unsigned
      Gx, Gy                                  : +-1020           -> 11 bits signed
      |Gx|, |Gy|                              : max 1020         -> 10 bits unsigned
      |Gx| + |Gy|                             : max 2040         -> 11 bits unsigned
    */

    // positive and negative halves of both kernels
    wire [9:0] gxPos = pxReg[2] + (pxReg[5]<<1) + pxReg[8];
    wire [9:0] gxNeg = pxReg[0] + (pxReg[3]<<1) + pxReg[6];
    wire [9:0] gyPos = pxReg[0] + (pxReg[1]<<1) + pxReg[2];
    wire [9:0] gyNeg = pxReg[6] + (pxReg[7]<<1) + pxReg[8];

    wire signed [10:0] Gx = $signed({1'b0, gxPos}) - $signed({1'b0, gxNeg});
    wire signed [10:0] Gy = $signed({1'b0, gyPos}) - $signed({1'b0, gyNeg});

    wire [9:0]  AbsGx = Gx[10] ? -Gx : Gx;
    wire [9:0]  AbsGy = Gy[10] ? -Gy : Gy;
    wire [10:0] magnitude = AbsGx + AbsGy;

    wire [31:0] sobelResult = (sobelOP && (magnitude > threshold)) ? 32'hFF : 32'd0;


/*
* RESULT OUTPUT
*/

    // ci done at same time as sobel op
    assign ciDone = sobelOP | (isMyCi & ~grayscaleOP);

    assign ciResult = sobelResult;

endmodule

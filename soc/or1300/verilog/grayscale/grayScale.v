
module rgb2grayscale #(
    parameter [7:0] customInstructionId = 8'd0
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

    reg s_doneReg;

    // Registered grayscale result
    reg [31:0] pixGrayscaleReg2;

    /*
     * Extract RGB565 pixels
     */

    wire [15:0] pixels [0:3];
    wire [7:0] grayscale [0:3];

    // ciValueA / ciValueB are raw words from the camera buffer (no software swap)
    assign pixels[0] = {ciValueA[23:16], ciValueA[31:24]};
    assign pixels[1] = {ciValueA[7:0],   ciValueA[15:8]};
    assign pixels[2] = {ciValueB[23:16], ciValueB[31:24]};
    assign pixels[3] = {ciValueB[7:0],   ciValueB[15:8]};

    /*
     * Four parallel grayscale units
     */
    genvar i;

    generate
        for (i = 0; i < 4; i = i + 1) begin : grayscale_gen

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
     * Register results
     */
    always @(posedge clock or posedge reset) begin

        if (reset) begin
            s_doneReg <= 1'b0;
            pixGrayscaleReg2 <= 32'b0;
        end
        else begin
            s_doneReg <= isMyCi;

            if (isMyCi) begin
                pixGrayscaleReg2 <= {
                    grayscale[0],
                    grayscale[1],
                    grayscale[2],
                    grayscale[3]
                };
            end
        end

    end

    /*
     * Outputs
     */
    assign ciDone   = s_doneReg;
    assign ciResult = s_doneReg ? pixGrayscaleReg2 : 32'd0;

endmodule

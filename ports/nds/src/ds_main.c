/* M0: boot layer for the Nintendo DS port. Nothing of the game yet. */
#include <nds.h>
#include <stdio.h>

int main(void)
{
    consoleDemoInit();            /* text console on the sub screen */
    videoSetMode(MODE_0_2D);      /* main screen: cleared, no 3D yet */
    setBackdropColor(RGB15(0, 0, 8));

    printf("Pepsiman DS port\n");
    printf("M0: boot layer\n\n");
    printf("game main(): not linked yet\n");

    int frame = 0;
    for (;;) {
        swiWaitForVBlank();
        scanKeys();
        if ((frame++ & 63) == 0) {
            printf("\x1b[6;0Hframe %d keys %04x   ", frame, (unsigned)keysHeld());
        }
    }
    return 0;
}

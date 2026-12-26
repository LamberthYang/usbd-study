#include "gd32f30x.h"
#include "systick.h"
#include <stdio.h>
#include "main.h"
#include "usb_cdc_app.h"


/*!
    \brief      main function
    \param[in]  none
    \param[out] none
    \retval     none
*/

int main(void)
{
    uint8_t buf[64];
    uint16_t len;
    systick_config();
    usb_cdc_init();


    while (1){
        usb_cdc_task();

        
	}
    
}



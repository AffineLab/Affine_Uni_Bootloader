#ifndef TEST_STM32_PCD_MAIN_H
#define TEST_STM32_PCD_MAIN_H

#include <stdint.h>

typedef struct { uint16_t pma; uint8_t type, is_stall; } endpoint_t;
typedef struct
{
    endpoint_t IN_ep[8], OUT_ep[8];
    uint32_t Setup[2];
} PCD_HandleTypeDef;

#define HAL_OK 0
#define PCD_SNG_BUF 0
extern const uint32_t fake_uid[3];
#define UID_BASE fake_uid

int HAL_PCDEx_PMAConfig(PCD_HandleTypeDef *, uint8_t, uint8_t, uint16_t);
int HAL_PCD_Start(PCD_HandleTypeDef *);
int HAL_PCD_DevDisconnect(PCD_HandleTypeDef *);
int HAL_PCD_EP_Transmit(PCD_HandleTypeDef *, uint8_t, uint8_t *, uint16_t);
int HAL_PCD_EP_Receive(PCD_HandleTypeDef *, uint8_t, uint8_t *, uint16_t);
int HAL_PCD_EP_Open(PCD_HandleTypeDef *, uint8_t, uint16_t, uint8_t);
int HAL_PCD_EP_Close(PCD_HandleTypeDef *, uint8_t);
int HAL_PCD_SetAddress(PCD_HandleTypeDef *, uint8_t);
int HAL_PCD_EP_SetStall(PCD_HandleTypeDef *, uint8_t);
int HAL_PCD_EP_ClrStall(PCD_HandleTypeDef *, uint8_t);
uint32_t HAL_PCD_EP_GetRxCount(PCD_HandleTypeDef *, uint8_t);
uint32_t HAL_GetTick(void);

void HAL_PCD_ResetCallback(PCD_HandleTypeDef *);
void HAL_PCD_SetupStageCallback(PCD_HandleTypeDef *);

#endif

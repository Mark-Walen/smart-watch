#include "rtconfig.h"
#include "bf0_hal.h"
#include "drv_io.h"
#include <stdio.h>

#define I2C_TIMEOUT_MS  100U
#define I2C_SPEED_HZ    100000U

#ifdef CONSOLE_UART1
#define UART_INSTANCE hwp_usart1
#elif defined(CONSOLE_UART3)
#define UART_INSTANCE hwp_usart3
#elif defined(CONSOLE_UART4)
#define UART_INSTANCE hwp_usart4
#else
#error Unsupported console UART
#endif

static UART_HandleTypeDef uart_handle;
static I2C_HandleTypeDef i2c3_handle;

void SysTick_Handler(void)
{
    HAL_IncTick();
}

int _write(int fd, char *ptr, int len)
{
    if (fd > 2)
        return -1;

    return HAL_UART_Transmit(&uart_handle, (uint8_t *)ptr, len, 0xFFFF) == HAL_OK
           ? len : -1;
}

static void console_init(void)
{
    uart_handle.Instance = UART_INSTANCE;
    uart_handle.Init.BaudRate = 1000000;
    uart_handle.Init.WordLength = UART_WORDLENGTH_8B;
    uart_handle.Init.StopBits = UART_STOPBITS_1;
    uart_handle.Init.Parity = UART_PARITY_NONE;
    uart_handle.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    uart_handle.Init.Mode = UART_MODE_TX_RX;
    uart_handle.Init.OverSampling = UART_OVERSAMPLING_16;
    HAL_UART_Init(&uart_handle);
}

static HAL_StatusTypeDef i2c3_init(void)
{
    HAL_StatusTypeDef status;

    HAL_RCC_EnableModule(RCC_MOD_I2C3);
    HAL_PIN_Set(PAD_PA44, I2C3_SCL, PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA43, I2C3_SDA, PIN_PULLUP, 1);

    i2c3_handle.Instance = I2C3;
    i2c3_handle.Mode = HAL_I2C_MODE_MASTER;
    i2c3_handle.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    i2c3_handle.Init.ClockSpeed = I2C_SPEED_HZ;
    i2c3_handle.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;

    printf("I2C3 INIT begin: SCL=PA44 SDA=PA43 speed=%lu\r\n",
           (unsigned long)I2C_SPEED_HZ);
    status = HAL_I2C_Init(&i2c3_handle);
    printf("I2C3 INIT end: status=%d error=0x%08lx\r\n",
           status, (unsigned long)i2c3_handle.ErrorCode);
    return status;
}

static void probe_register(const char *name, uint8_t address,
                           uint8_t reg, uint8_t expected)
{
    HAL_StatusTypeDef status;
    uint8_t value = 0xFF;

    i2c3_handle.ErrorCode = 0;
    __HAL_I2C_ENABLE(&i2c3_handle);
    printf("PROBE %-12s begin: addr=0x%02X reg=0x%02X\r\n",
           name, address, reg);
    status = HAL_I2C_Mem_Read(&i2c3_handle, address, reg,
                              I2C_MEMADD_SIZE_8BIT, &value, 1,
                              I2C_TIMEOUT_MS);
    printf("PROBE %-12s end: status=%d error=0x%08lx value=0x%02X expected=0x%02X %s\r\n",
           name, status, (unsigned long)i2c3_handle.ErrorCode,
           value, expected,
           (status == HAL_OK && value == expected) ? "PASS" : "FAIL");
    __HAL_I2C_DISABLE(&i2c3_handle);
}

int main(void)
{
    HAL_Init();
    console_init();

    printf("\r\nSF32LB52J SiFli HAL-only I2C3 diagnostic\r\n");
    printf("No Zephyr and no sensor drivers are present in this image.\r\n");

    if (i2c3_init() != HAL_OK)
    {
        printf("FATAL: I2C3 initialization failed.\r\n");
        while (1) { }
    }

    while (1)
    {
        printf("\r\n--- I2C3 probe cycle ---\r\n");
        probe_register("LSM6DS3TR-C", 0x6A, 0x0F, 0x6A);
        probe_register("MMC5603NJ",    0x30, 0x39, 0x10);
        probe_register("LTR-303ALS",   0x29, 0x86, 0xA0);
        HAL_Delay(2000);
    }
}

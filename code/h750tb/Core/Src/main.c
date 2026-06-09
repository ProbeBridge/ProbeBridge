/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <stddef.h>
#include <string.h>

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */
typedef struct
{
  GPIO_TypeDef *port;
  uint16_t pin;
  uint8_t alternate;
  const char *name;
} HBTest_QspiPin;

typedef struct
{
  const char *name;
  uint32_t flash_id;
  HBTest_QspiPin clk;
  HBTest_QspiPin ncs;
  HBTest_QspiPin io0;
  HBTest_QspiPin io1;
  HBTest_QspiPin io2;
  HBTest_QspiPin io3;
} HBTest_QspiCandidate;

typedef struct
{
  uint8_t id[3];
  uint8_t sr1;
  uint8_t sr2;
  uint8_t quad[16];
  HAL_StatusTypeDef status;
  HAL_StatusTypeDef quad_status;
  uint32_t error;
  uint32_t quad_error;
} HBTest_QspiResult;

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define HBTEST_UART_BLOCK_SIZE 1024U
#define HBTEST_SWO_BAUD 58594U
#define HBTEST_PB3_BOOT_MARKER 0U
#define HBTEST_PB3_GPIO_UART_4800_TEST 0U
#define HBTEST_QSPI_EXPECTED_ID0 0xEFU
#define HBTEST_QSPI_EXPECTED_ID1 0x40U
#define HBTEST_QSPI_EXPECTED_ID2 0x18U
#define HBTEST_CORESIGHT_UNLOCK 0xC5ACCE55U
#define HBTEST_SWO_BASE 0x5C003000UL
#define HBTEST_SWTF_BASE 0x5C004000UL
#define HBTEST_SWO_CODR  (*(volatile uint32_t *)(HBTEST_SWO_BASE + 0x010UL))
#define HBTEST_SWO_SPPR  (*(volatile uint32_t *)(HBTEST_SWO_BASE + 0x0F0UL))
#define HBTEST_SWO_LAR   (*(volatile uint32_t *)(HBTEST_SWO_BASE + 0xFB0UL))
#define HBTEST_SWTF_CTRL (*(volatile uint32_t *)(HBTEST_SWTF_BASE + 0x000UL))
#define HBTEST_SWTF_LAR  (*(volatile uint32_t *)(HBTEST_SWTF_BASE + 0xFB0UL))
#define HBTEST_ITM_STIM0_READY (*(volatile uint32_t *)0xE0000000UL)
#define HBTEST_ITM_STIM0_U8 (*(volatile uint8_t *)0xE0000000UL)

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/

DAC_HandleTypeDef hdac1;

I2C_HandleTypeDef hi2c1;
I2C_HandleTypeDef hi2c2;

QSPI_HandleTypeDef hqspi;

SPI_HandleTypeDef hspi2;

TIM_HandleTypeDef htim1;
TIM_HandleTypeDef htim2;
TIM_HandleTypeDef htim3;
TIM_HandleTypeDef htim4;

UART_HandleTypeDef huart1;

PCD_HandleTypeDef hpcd_USB_OTG_FS;

/* USER CODE BEGIN PV */
static uint8_t hbtest_uart_rx[HBTEST_UART_BLOCK_SIZE];
static uint8_t hbtest_uart_tx[HBTEST_UART_BLOCK_SIZE];
static uint32_t hbtest_uart_seed;
static uint32_t hbtest_swo_seed;
static uint32_t hbtest_qspi_report_last_ms;
static uint32_t hbtest_qspi_report_count;
volatile uint32_t hbtest_swo_stream_enable;
volatile uint32_t hbtest_swo_stream_bytes_per_service = 256U;
volatile uint32_t hbtest_uart_stream_enable;

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MPU_Config(void);
static void MX_GPIO_Init(void);
static void MX_DAC1_Init(void);
static void MX_I2C1_Init(void);
static void MX_I2C2_Init(void);
static void MX_QUADSPI_Init(void);
static void MX_SPI2_Init(void);
static void MX_TIM1_Init(void);
static void MX_TIM2_Init(void);
static void MX_TIM3_Init(void);
static void MX_TIM4_Init(void);
static void MX_USART1_UART_Init(void);
static void MX_USB_OTG_FS_PCD_Init(void);
/* USER CODE BEGIN PFP */
static void HBTest_Init(void);
static void HBTest_Service(void);
static void HBTest_PB3_PulseBootMarker(void);
static void HBTest_PB3_GpioUart4800Test(void);
static void HBTest_SWO_Init(uint32_t baudrate);
static uint32_t HBTest_SWO_WriteByte(uint8_t value);
static void HBTest_SWO_WriteString(const char *text);
static void HBTest_SWO_WriteHex8(uint8_t value);
static void HBTest_SWO_WriteHex32(uint32_t value);
static void HBTest_QSPI_Scan(void);
static void HBTest_QSPI_PrintReport(void);

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MPU Configuration--------------------------------------------------------*/
  MPU_Config();

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_DAC1_Init();
  MX_I2C1_Init();
  MX_I2C2_Init();
  MX_QUADSPI_Init();
  MX_SPI2_Init();
  MX_TIM1_Init();
  MX_TIM2_Init();
  MX_TIM3_Init();
  MX_TIM4_Init();
  MX_USART1_UART_Init();
  MX_USB_OTG_FS_PCD_Init();
  /* USER CODE BEGIN 2 */
  HBTest_Init();

  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    HBTest_Service();
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Supply configuration update enable
  */
  HAL_PWREx_ConfigSupply(PWR_LDO_SUPPLY);

  /** Configure the main internal regulator output voltage
  */
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE0);

  while(!__HAL_PWR_GET_FLAG(PWR_FLAG_VOSRDY)) {}

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLM = 5;
  RCC_OscInitStruct.PLL.PLLN = 192;
  RCC_OscInitStruct.PLL.PLLP = 2;
  RCC_OscInitStruct.PLL.PLLQ = 15;
  RCC_OscInitStruct.PLL.PLLR = 2;
  RCC_OscInitStruct.PLL.PLLRGE = RCC_PLL1VCIRANGE_2;
  RCC_OscInitStruct.PLL.PLLVCOSEL = RCC_PLL1VCOWIDE;
  RCC_OscInitStruct.PLL.PLLFRACN = 0;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2
                              |RCC_CLOCKTYPE_D3PCLK1|RCC_CLOCKTYPE_D1PCLK1;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.SYSCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB3CLKDivider = RCC_APB3_DIV2;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_APB1_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_APB2_DIV2;
  RCC_ClkInitStruct.APB4CLKDivider = RCC_APB4_DIV2;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief DAC1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_DAC1_Init(void)
{

  /* USER CODE BEGIN DAC1_Init 0 */

  /* USER CODE END DAC1_Init 0 */

  DAC_ChannelConfTypeDef sConfig = {0};

  /* USER CODE BEGIN DAC1_Init 1 */

  /* USER CODE END DAC1_Init 1 */

  /** DAC Initialization
  */
  hdac1.Instance = DAC1;
  if (HAL_DAC_Init(&hdac1) != HAL_OK)
  {
    Error_Handler();
  }

  /** DAC channel OUT1 config
  */
  sConfig.DAC_SampleAndHold = DAC_SAMPLEANDHOLD_DISABLE;
  sConfig.DAC_Trigger = DAC_TRIGGER_NONE;
  sConfig.DAC_OutputBuffer = DAC_OUTPUTBUFFER_ENABLE;
  sConfig.DAC_ConnectOnChipPeripheral = DAC_CHIPCONNECT_DISABLE;
  sConfig.DAC_UserTrimming = DAC_TRIMMING_FACTORY;
  if (HAL_DAC_ConfigChannel(&hdac1, &sConfig, DAC_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }

  /** DAC channel OUT2 config
  */
  if (HAL_DAC_ConfigChannel(&hdac1, &sConfig, DAC_CHANNEL_2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN DAC1_Init 2 */

  /* USER CODE END DAC1_Init 2 */

}

/**
  * @brief I2C1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C1_Init(void)
{

  /* USER CODE BEGIN I2C1_Init 0 */

  /* USER CODE END I2C1_Init 0 */

  /* USER CODE BEGIN I2C1_Init 1 */

  /* USER CODE END I2C1_Init 1 */
  hi2c1.Instance = I2C1;
  hi2c1.Init.Timing = 0x0050174F;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Analogue filter
  */
  if (HAL_I2CEx_ConfigAnalogFilter(&hi2c1, I2C_ANALOGFILTER_ENABLE) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Digital filter
  */
  if (HAL_I2CEx_ConfigDigitalFilter(&hi2c1, 0) != HAL_OK)
  {
    Error_Handler();
  }

  /** I2C Enable Fast Mode Plus
  */
  HAL_I2CEx_EnableFastModePlus(I2C_FASTMODEPLUS_I2C1);
  /* USER CODE BEGIN I2C1_Init 2 */

  /* USER CODE END I2C1_Init 2 */

}

/**
  * @brief I2C2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C2_Init(void)
{

  /* USER CODE BEGIN I2C2_Init 0 */

  /* USER CODE END I2C2_Init 0 */

  /* USER CODE BEGIN I2C2_Init 1 */

  /* USER CODE END I2C2_Init 1 */
  hi2c2.Instance = I2C2;
  hi2c2.Init.Timing = 0x0050174F;
  hi2c2.Init.OwnAddress1 = 0;
  hi2c2.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c2.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c2.Init.OwnAddress2 = 0;
  hi2c2.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
  hi2c2.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c2.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c2) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Analogue filter
  */
  if (HAL_I2CEx_ConfigAnalogFilter(&hi2c2, I2C_ANALOGFILTER_ENABLE) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Digital filter
  */
  if (HAL_I2CEx_ConfigDigitalFilter(&hi2c2, 0) != HAL_OK)
  {
    Error_Handler();
  }

  /** I2C Enable Fast Mode Plus
  */
  HAL_I2CEx_EnableFastModePlus(I2C_FASTMODEPLUS_I2C2);
  /* USER CODE BEGIN I2C2_Init 2 */

  /* USER CODE END I2C2_Init 2 */

}

/**
  * @brief QUADSPI Initialization Function
  * @param None
  * @retval None
  */
static void MX_QUADSPI_Init(void)
{

  /* USER CODE BEGIN QUADSPI_Init 0 */

  /* USER CODE END QUADSPI_Init 0 */

  /* USER CODE BEGIN QUADSPI_Init 1 */

  /* USER CODE END QUADSPI_Init 1 */
  /* QUADSPI parameter configuration*/
  hqspi.Instance = QUADSPI;
  hqspi.Init.ClockPrescaler = 255;
  hqspi.Init.FifoThreshold = 1;
  hqspi.Init.SampleShifting = QSPI_SAMPLE_SHIFTING_NONE;
  hqspi.Init.FlashSize = 1;
  hqspi.Init.ChipSelectHighTime = QSPI_CS_HIGH_TIME_1_CYCLE;
  hqspi.Init.ClockMode = QSPI_CLOCK_MODE_0;
  hqspi.Init.FlashID = QSPI_FLASH_ID_1;
  hqspi.Init.DualFlash = QSPI_DUALFLASH_DISABLE;
  if (HAL_QSPI_Init(&hqspi) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN QUADSPI_Init 2 */

  /* USER CODE END QUADSPI_Init 2 */

}

/**
  * @brief SPI2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_SPI2_Init(void)
{

  /* USER CODE BEGIN SPI2_Init 0 */

  /* USER CODE END SPI2_Init 0 */

  /* USER CODE BEGIN SPI2_Init 1 */

  /* USER CODE END SPI2_Init 1 */
  /* SPI2 parameter configuration*/
  hspi2.Instance = SPI2;
  hspi2.Init.Mode = SPI_MODE_MASTER;
  hspi2.Init.Direction = SPI_DIRECTION_2LINES;
  hspi2.Init.DataSize = SPI_DATASIZE_8BIT;
  hspi2.Init.CLKPolarity = SPI_POLARITY_LOW;
  hspi2.Init.CLKPhase = SPI_PHASE_1EDGE;
  hspi2.Init.NSS = SPI_NSS_HARD_OUTPUT;
  hspi2.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_2;
  hspi2.Init.FirstBit = SPI_FIRSTBIT_MSB;
  hspi2.Init.TIMode = SPI_TIMODE_DISABLE;
  hspi2.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  hspi2.Init.CRCPolynomial = 0x0;
  hspi2.Init.NSSPMode = SPI_NSS_PULSE_ENABLE;
  hspi2.Init.NSSPolarity = SPI_NSS_POLARITY_LOW;
  hspi2.Init.FifoThreshold = SPI_FIFO_THRESHOLD_01DATA;
  hspi2.Init.TxCRCInitializationPattern = SPI_CRC_INITIALIZATION_ALL_ZERO_PATTERN;
  hspi2.Init.RxCRCInitializationPattern = SPI_CRC_INITIALIZATION_ALL_ZERO_PATTERN;
  hspi2.Init.MasterSSIdleness = SPI_MASTER_SS_IDLENESS_00CYCLE;
  hspi2.Init.MasterInterDataIdleness = SPI_MASTER_INTERDATA_IDLENESS_00CYCLE;
  hspi2.Init.MasterReceiverAutoSusp = SPI_MASTER_RX_AUTOSUSP_DISABLE;
  hspi2.Init.MasterKeepIOState = SPI_MASTER_KEEP_IO_STATE_DISABLE;
  hspi2.Init.IOSwap = SPI_IO_SWAP_DISABLE;
  if (HAL_SPI_Init(&hspi2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN SPI2_Init 2 */

  /* USER CODE END SPI2_Init 2 */

}

/**
  * @brief TIM1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM1_Init(void)
{

  /* USER CODE BEGIN TIM1_Init 0 */

  /* USER CODE END TIM1_Init 0 */

  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};
  TIM_BreakDeadTimeConfigTypeDef sBreakDeadTimeConfig = {0};

  /* USER CODE BEGIN TIM1_Init 1 */

  /* USER CODE END TIM1_Init 1 */
  htim1.Instance = TIM1;
  htim1.Init.Prescaler = 0;
  htim1.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim1.Init.Period = 65535;
  htim1.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim1.Init.RepetitionCounter = 0;
  htim1.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_PWM_Init(&htim1) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterOutputTrigger2 = TIM_TRGO2_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim1, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCNPolarity = TIM_OCNPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  sConfigOC.OCIdleState = TIM_OCIDLESTATE_RESET;
  sConfigOC.OCNIdleState = TIM_OCNIDLESTATE_RESET;
  if (HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_2) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_3) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_4) != HAL_OK)
  {
    Error_Handler();
  }
  sBreakDeadTimeConfig.OffStateRunMode = TIM_OSSR_DISABLE;
  sBreakDeadTimeConfig.OffStateIDLEMode = TIM_OSSI_DISABLE;
  sBreakDeadTimeConfig.LockLevel = TIM_LOCKLEVEL_OFF;
  sBreakDeadTimeConfig.DeadTime = 0;
  sBreakDeadTimeConfig.BreakState = TIM_BREAK_DISABLE;
  sBreakDeadTimeConfig.BreakPolarity = TIM_BREAKPOLARITY_HIGH;
  sBreakDeadTimeConfig.BreakFilter = 0;
  sBreakDeadTimeConfig.Break2State = TIM_BREAK2_DISABLE;
  sBreakDeadTimeConfig.Break2Polarity = TIM_BREAK2POLARITY_HIGH;
  sBreakDeadTimeConfig.Break2Filter = 0;
  sBreakDeadTimeConfig.AutomaticOutput = TIM_AUTOMATICOUTPUT_DISABLE;
  if (HAL_TIMEx_ConfigBreakDeadTime(&htim1, &sBreakDeadTimeConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM1_Init 2 */

  /* USER CODE END TIM1_Init 2 */
  HAL_TIM_MspPostInit(&htim1);

}

/**
  * @brief TIM2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM2_Init(void)
{

  /* USER CODE BEGIN TIM2_Init 0 */

  /* USER CODE END TIM2_Init 0 */

  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};

  /* USER CODE BEGIN TIM2_Init 1 */

  /* USER CODE END TIM2_Init 1 */
  htim2.Instance = TIM2;
  htim2.Init.Prescaler = 0;
  htim2.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim2.Init.Period = 4294967295;
  htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_PWM_Init(&htim2) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_OC_Init(&htim2) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim2, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_PWM_ConfigChannel(&htim2, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim2, &sConfigOC, TIM_CHANNEL_2) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim2, &sConfigOC, TIM_CHANNEL_3) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_TIMING;
  if (HAL_TIM_OC_ConfigChannel(&htim2, &sConfigOC, TIM_CHANNEL_4) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM2_Init 2 */

  /* USER CODE END TIM2_Init 2 */
  HAL_TIM_MspPostInit(&htim2);

}

/**
  * @brief TIM3 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM3_Init(void)
{

  /* USER CODE BEGIN TIM3_Init 0 */

  /* USER CODE END TIM3_Init 0 */

  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};

  /* USER CODE BEGIN TIM3_Init 1 */

  /* USER CODE END TIM3_Init 1 */
  htim3.Instance = TIM3;
  htim3.Init.Prescaler = 0;
  htim3.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim3.Init.Period = 65535;
  htim3.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim3.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_PWM_Init(&htim3) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim3, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_PWM_ConfigChannel(&htim3, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim3, &sConfigOC, TIM_CHANNEL_2) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim3, &sConfigOC, TIM_CHANNEL_3) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim3, &sConfigOC, TIM_CHANNEL_4) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM3_Init 2 */

  /* USER CODE END TIM3_Init 2 */
  HAL_TIM_MspPostInit(&htim3);

}

/**
  * @brief TIM4 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM4_Init(void)
{

  /* USER CODE BEGIN TIM4_Init 0 */

  /* USER CODE END TIM4_Init 0 */

  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};

  /* USER CODE BEGIN TIM4_Init 1 */

  /* USER CODE END TIM4_Init 1 */
  htim4.Instance = TIM4;
  htim4.Init.Prescaler = 0;
  htim4.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim4.Init.Period = 65535;
  htim4.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim4.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_PWM_Init(&htim4) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim4, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_PWM_ConfigChannel(&htim4, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim4, &sConfigOC, TIM_CHANNEL_2) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim4, &sConfigOC, TIM_CHANNEL_3) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim4, &sConfigOC, TIM_CHANNEL_4) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM4_Init 2 */

  /* USER CODE END TIM4_Init 2 */
  HAL_TIM_MspPostInit(&htim4);

}

/**
  * @brief USART1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART1_UART_Init(void)
{

  /* USER CODE BEGIN USART1_Init 0 */

  /* USER CODE END USART1_Init 0 */

  /* USER CODE BEGIN USART1_Init 1 */

  /* USER CODE END USART1_Init 1 */
  huart1.Instance = USART1;
  huart1.Init.BaudRate = 5000000;
  huart1.Init.WordLength = UART_WORDLENGTH_8B;
  huart1.Init.StopBits = UART_STOPBITS_1;
  huart1.Init.Parity = UART_PARITY_NONE;
  huart1.Init.Mode = UART_MODE_TX_RX;
  huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_8;
  huart1.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  huart1.Init.ClockPrescaler = UART_PRESCALER_DIV1;
  huart1.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&huart1) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_SetTxFifoThreshold(&huart1, UART_TXFIFO_THRESHOLD_1_8) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_SetRxFifoThreshold(&huart1, UART_RXFIFO_THRESHOLD_1_8) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_DisableFifoMode(&huart1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART1_Init 2 */

  /* USER CODE END USART1_Init 2 */

}

/**
  * @brief USB_OTG_FS Initialization Function
  * @param None
  * @retval None
  */
static void MX_USB_OTG_FS_PCD_Init(void)
{

  /* USER CODE BEGIN USB_OTG_FS_Init 0 */

  /* USER CODE END USB_OTG_FS_Init 0 */

  /* USER CODE BEGIN USB_OTG_FS_Init 1 */

  /* USER CODE END USB_OTG_FS_Init 1 */
  hpcd_USB_OTG_FS.Instance = USB_OTG_FS;
  hpcd_USB_OTG_FS.Init.dev_endpoints = 9;
  hpcd_USB_OTG_FS.Init.speed = PCD_SPEED_FULL;
  hpcd_USB_OTG_FS.Init.dma_enable = DISABLE;
  hpcd_USB_OTG_FS.Init.phy_itface = PCD_PHY_EMBEDDED;
  hpcd_USB_OTG_FS.Init.Sof_enable = DISABLE;
  hpcd_USB_OTG_FS.Init.low_power_enable = DISABLE;
  hpcd_USB_OTG_FS.Init.lpm_enable = DISABLE;
  hpcd_USB_OTG_FS.Init.battery_charging_enable = DISABLE;
  hpcd_USB_OTG_FS.Init.vbus_sensing_enable = DISABLE;
  hpcd_USB_OTG_FS.Init.use_dedicated_ep1 = DISABLE;
  if (HAL_PCD_Init(&hpcd_USB_OTG_FS) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USB_OTG_FS_Init 2 */

  /* USER CODE END USB_OTG_FS_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOE_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE();

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */
static const HBTest_QspiPin HB_QSPI_PB2_AF9 = {GPIOB, GPIO_PIN_2, GPIO_AF9_QUADSPI, "PB2"};
static const HBTest_QspiPin HB_QSPI_PB6_AF10 = {GPIOB, GPIO_PIN_6, GPIO_AF10_QUADSPI, "PB6"};
static const HBTest_QspiPin HB_QSPI_PB10_AF9 = {GPIOB, GPIO_PIN_10, GPIO_AF9_QUADSPI, "PB10"};
static const HBTest_QspiPin HB_QSPI_PC9_AF9 = {GPIOC, GPIO_PIN_9, GPIO_AF9_QUADSPI, "PC9"};
static const HBTest_QspiPin HB_QSPI_PC10_AF9 = {GPIOC, GPIO_PIN_10, GPIO_AF9_QUADSPI, "PC10"};
static const HBTest_QspiPin HB_QSPI_PC11_AF9 = {GPIOC, GPIO_PIN_11, GPIO_AF9_QUADSPI, "PC11"};
static const HBTest_QspiPin HB_QSPI_PD11_AF9 = {GPIOD, GPIO_PIN_11, GPIO_AF9_QUADSPI, "PD11"};
static const HBTest_QspiPin HB_QSPI_PD12_AF9 = {GPIOD, GPIO_PIN_12, GPIO_AF9_QUADSPI, "PD12"};
static const HBTest_QspiPin HB_QSPI_PD13_AF9 = {GPIOD, GPIO_PIN_13, GPIO_AF9_QUADSPI, "PD13"};
static const HBTest_QspiPin HB_QSPI_PE2_AF9 = {GPIOE, GPIO_PIN_2, GPIO_AF9_QUADSPI, "PE2"};
static const HBTest_QspiPin HB_QSPI_PE7_AF10 = {GPIOE, GPIO_PIN_7, GPIO_AF10_QUADSPI, "PE7"};
static const HBTest_QspiPin HB_QSPI_PE8_AF10 = {GPIOE, GPIO_PIN_8, GPIO_AF10_QUADSPI, "PE8"};
static const HBTest_QspiPin HB_QSPI_PE9_AF10 = {GPIOE, GPIO_PIN_9, GPIO_AF10_QUADSPI, "PE9"};
static const HBTest_QspiPin HB_QSPI_PE10_AF10 = {GPIOE, GPIO_PIN_10, GPIO_AF10_QUADSPI, "PE10"};
static const HBTest_QspiPin HB_QSPI_PA1_AF9 = {GPIOA, GPIO_PIN_1, GPIO_AF9_QUADSPI, "PA1"};

#define HB_QSPI_BK1(name, ncs, io0, io1, io3) \
  {name, QSPI_FLASH_ID_1, HB_QSPI_PB2_AF9, ncs, io0, io1, HB_QSPI_PE2_AF9, io3}

static const HBTest_QspiCandidate hbtest_qspi_candidates[] = {
  HB_QSPI_BK1("BK1_PB6_PD11_PD12_PD13", HB_QSPI_PB6_AF10, HB_QSPI_PD11_AF9, HB_QSPI_PD12_AF9, HB_QSPI_PD13_AF9),
  HB_QSPI_BK1("BK1_PB6_PD11_PC10_PD13", HB_QSPI_PB6_AF10, HB_QSPI_PD11_AF9, HB_QSPI_PC10_AF9, HB_QSPI_PD13_AF9),
  HB_QSPI_BK1("BK1_PB6_PC9_PD12_PD13", HB_QSPI_PB6_AF10, HB_QSPI_PC9_AF9, HB_QSPI_PD12_AF9, HB_QSPI_PD13_AF9),
  HB_QSPI_BK1("BK1_PB6_PC9_PC10_PD13", HB_QSPI_PB6_AF10, HB_QSPI_PC9_AF9, HB_QSPI_PC10_AF9, HB_QSPI_PD13_AF9),
  HB_QSPI_BK1("BK1_PB10_PD11_PD12_PD13", HB_QSPI_PB10_AF9, HB_QSPI_PD11_AF9, HB_QSPI_PD12_AF9, HB_QSPI_PD13_AF9),
  HB_QSPI_BK1("BK1_PB10_PD11_PC10_PD13", HB_QSPI_PB10_AF9, HB_QSPI_PD11_AF9, HB_QSPI_PC10_AF9, HB_QSPI_PD13_AF9),
  HB_QSPI_BK1("BK1_PB10_PC9_PD12_PD13", HB_QSPI_PB10_AF9, HB_QSPI_PC9_AF9, HB_QSPI_PD12_AF9, HB_QSPI_PD13_AF9),
  HB_QSPI_BK1("BK1_PB10_PC9_PC10_PD13", HB_QSPI_PB10_AF9, HB_QSPI_PC9_AF9, HB_QSPI_PC10_AF9, HB_QSPI_PD13_AF9),
  HB_QSPI_BK1("BK1_PB6_PD11_PD12_PA1", HB_QSPI_PB6_AF10, HB_QSPI_PD11_AF9, HB_QSPI_PD12_AF9, HB_QSPI_PA1_AF9),
  HB_QSPI_BK1("BK1_PB6_PD11_PC10_PA1", HB_QSPI_PB6_AF10, HB_QSPI_PD11_AF9, HB_QSPI_PC10_AF9, HB_QSPI_PA1_AF9),
  HB_QSPI_BK1("BK1_PB6_PC9_PD12_PA1", HB_QSPI_PB6_AF10, HB_QSPI_PC9_AF9, HB_QSPI_PD12_AF9, HB_QSPI_PA1_AF9),
  HB_QSPI_BK1("BK1_PB6_PC9_PC10_PA1", HB_QSPI_PB6_AF10, HB_QSPI_PC9_AF9, HB_QSPI_PC10_AF9, HB_QSPI_PA1_AF9),
  HB_QSPI_BK1("BK1_PB10_PD11_PD12_PA1", HB_QSPI_PB10_AF9, HB_QSPI_PD11_AF9, HB_QSPI_PD12_AF9, HB_QSPI_PA1_AF9),
  HB_QSPI_BK1("BK1_PB10_PD11_PC10_PA1", HB_QSPI_PB10_AF9, HB_QSPI_PD11_AF9, HB_QSPI_PC10_AF9, HB_QSPI_PA1_AF9),
  HB_QSPI_BK1("BK1_PB10_PC9_PD12_PA1", HB_QSPI_PB10_AF9, HB_QSPI_PC9_AF9, HB_QSPI_PD12_AF9, HB_QSPI_PA1_AF9),
  HB_QSPI_BK1("BK1_PB10_PC9_PC10_PA1", HB_QSPI_PB10_AF9, HB_QSPI_PC9_AF9, HB_QSPI_PC10_AF9, HB_QSPI_PA1_AF9),
  {"BK2_PC11_PE7_PE8_PE9_PE10", QSPI_FLASH_ID_2, HB_QSPI_PB2_AF9, HB_QSPI_PC11_AF9,
   HB_QSPI_PE7_AF10, HB_QSPI_PE8_AF10, HB_QSPI_PE9_AF10, HB_QSPI_PE10_AF10},
};

static HBTest_QspiResult hbtest_qspi_results[sizeof(hbtest_qspi_candidates) / sizeof(hbtest_qspi_candidates[0])];

static void HBTest_QSPI_AllCandidatePinsAnalog(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
  GPIO_InitStruct.Pull = GPIO_NOPULL;

  GPIO_InitStruct.Pin = GPIO_PIN_1;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = GPIO_PIN_2 | GPIO_PIN_6 | GPIO_PIN_10;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = GPIO_PIN_9 | GPIO_PIN_10 | GPIO_PIN_11;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = GPIO_PIN_11 | GPIO_PIN_12 | GPIO_PIN_13;
  HAL_GPIO_Init(GPIOD, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = GPIO_PIN_2 | GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);
}

static void HBTest_QSPI_PinAF(const HBTest_QspiPin *pin, uint32_t pull)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  GPIO_InitStruct.Pin = pin->pin;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = pull;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = pin->alternate;
  HAL_GPIO_Init(pin->port, &GPIO_InitStruct);
}

static void HBTest_QSPI_ApplyPins(const HBTest_QspiCandidate *candidate)
{
  HBTest_QSPI_AllCandidatePinsAnalog();
  HBTest_QSPI_PinAF(&candidate->clk, GPIO_NOPULL);
  HBTest_QSPI_PinAF(&candidate->ncs, GPIO_PULLUP);
  HBTest_QSPI_PinAF(&candidate->io0, GPIO_NOPULL);
  HBTest_QSPI_PinAF(&candidate->io1, GPIO_PULLUP);
  HBTest_QSPI_PinAF(&candidate->io2, GPIO_PULLUP);
  HBTest_QSPI_PinAF(&candidate->io3, GPIO_PULLUP);
}

static HAL_StatusTypeDef HBTest_QSPI_Command0(uint8_t instruction)
{
  QSPI_CommandTypeDef cmd = {0};

  cmd.Instruction = instruction;
  cmd.InstructionMode = QSPI_INSTRUCTION_1_LINE;
  cmd.AddressMode = QSPI_ADDRESS_NONE;
  cmd.AlternateByteMode = QSPI_ALTERNATE_BYTES_NONE;
  cmd.DataMode = QSPI_DATA_NONE;
  cmd.DummyCycles = 0;
  cmd.DdrMode = QSPI_DDR_MODE_DISABLE;
  cmd.DdrHoldHalfCycle = QSPI_DDR_HHC_ANALOG_DELAY;
  cmd.SIOOMode = QSPI_SIOO_INST_EVERY_CMD;
  return HAL_QSPI_Command(&hqspi, &cmd, 50);
}

static HAL_StatusTypeDef HBTest_QSPI_Read1(uint8_t instruction, uint8_t *data, uint32_t length)
{
  QSPI_CommandTypeDef cmd = {0};

  cmd.Instruction = instruction;
  cmd.InstructionMode = QSPI_INSTRUCTION_1_LINE;
  cmd.AddressMode = QSPI_ADDRESS_NONE;
  cmd.AlternateByteMode = QSPI_ALTERNATE_BYTES_NONE;
  cmd.DataMode = QSPI_DATA_1_LINE;
  cmd.NbData = length;
  cmd.DummyCycles = 0U;
  cmd.DdrMode = QSPI_DDR_MODE_DISABLE;
  cmd.DdrHoldHalfCycle = QSPI_DDR_HHC_ANALOG_DELAY;
  cmd.SIOOMode = QSPI_SIOO_INST_EVERY_CMD;

  if (HAL_QSPI_Command(&hqspi, &cmd, 50) != HAL_OK)
  {
    return HAL_ERROR;
  }
  return HAL_QSPI_Receive(&hqspi, data, 50);
}

static HAL_StatusTypeDef HBTest_QSPI_ReadQuadOutput(uint32_t address, uint8_t *data, uint32_t length)
{
  QSPI_CommandTypeDef cmd = {0};

  cmd.Instruction = 0x6BU;
  cmd.InstructionMode = QSPI_INSTRUCTION_1_LINE;
  cmd.Address = address;
  cmd.AddressMode = QSPI_ADDRESS_1_LINE;
  cmd.AddressSize = QSPI_ADDRESS_24_BITS;
  cmd.AlternateByteMode = QSPI_ALTERNATE_BYTES_NONE;
  cmd.DataMode = QSPI_DATA_4_LINES;
  cmd.NbData = length;
  cmd.DummyCycles = 8U;
  cmd.DdrMode = QSPI_DDR_MODE_DISABLE;
  cmd.DdrHoldHalfCycle = QSPI_DDR_HHC_ANALOG_DELAY;
  cmd.SIOOMode = QSPI_SIOO_INST_EVERY_CMD;

  if (HAL_QSPI_Command(&hqspi, &cmd, 50) != HAL_OK)
  {
    return HAL_ERROR;
  }
  return HAL_QSPI_Receive(&hqspi, data, 50);
}

static HBTest_QspiResult HBTest_QSPI_ReadCandidate(const HBTest_QspiCandidate *candidate)
{
  HBTest_QspiResult result = {
    {0xFFU, 0xFFU, 0xFFU},
    0xFFU,
    0xFFU,
    {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
     0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU},
    HAL_ERROR,
    HAL_ERROR,
    0U,
    0U
  };

  HAL_QSPI_DeInit(&hqspi);
  HBTest_QSPI_AllCandidatePinsAnalog();

  hqspi.Instance = QUADSPI;
  hqspi.Init.ClockPrescaler = 23;
  hqspi.Init.FifoThreshold = 1;
  hqspi.Init.SampleShifting = QSPI_SAMPLE_SHIFTING_NONE;
  hqspi.Init.FlashSize = 23;
  hqspi.Init.ChipSelectHighTime = QSPI_CS_HIGH_TIME_4_CYCLE;
  hqspi.Init.ClockMode = QSPI_CLOCK_MODE_0;
  hqspi.Init.FlashID = candidate->flash_id;
  hqspi.Init.DualFlash = QSPI_DUALFLASH_DISABLE;

  result.status = HAL_QSPI_Init(&hqspi);
  HBTest_QSPI_ApplyPins(candidate);
  if (result.status != HAL_OK)
  {
    result.error = hqspi.ErrorCode;
    return result;
  }

  (void)HAL_QSPI_Abort(&hqspi);
  (void)HBTest_QSPI_Command0(0x66U);
  HAL_Delay(1);
  (void)HBTest_QSPI_Command0(0x99U);
  HAL_Delay(2);

  result.status = HBTest_QSPI_Read1(0x9FU, result.id, sizeof(result.id));
  result.error = hqspi.ErrorCode;
  (void)HBTest_QSPI_Read1(0x05U, &result.sr1, 1U);
  (void)HBTest_QSPI_Read1(0x35U, &result.sr2, 1U);
  result.quad_status = HBTest_QSPI_ReadQuadOutput(0U, result.quad, sizeof(result.quad));
  result.quad_error = hqspi.ErrorCode;
  (void)HAL_QSPI_Abort(&hqspi);
  return result;
}

static void HBTest_Init(void)
{
#if HBTEST_PB3_GPIO_UART_4800_TEST
  HBTest_PB3_GpioUart4800Test();
#endif
  for (uint32_t i = 0; i < sizeof(hbtest_uart_tx); ++i)
  {
    hbtest_uart_tx[i] = (uint8_t)(0x5AU ^ i ^ (i >> 3));
  }
  if (HBTEST_PB3_BOOT_MARKER != 0U)
  {
    HBTest_PB3_PulseBootMarker();
  }
  HBTest_SWO_Init(HBTEST_SWO_BAUD);
  HBTest_QSPI_Scan();
}

static void HBTest_Service(void)
{
  HAL_StatusTypeDef status;

  if ((hbtest_qspi_report_count < 10U) &&
      (hbtest_swo_stream_enable == 0U) &&
      (hbtest_uart_stream_enable == 0U))
  {
    uint32_t now = HAL_GetTick();
    if ((now - hbtest_qspi_report_last_ms) >= 1000U)
    {
      hbtest_qspi_report_last_ms = now;
      hbtest_qspi_report_count++;
      HBTest_QSPI_PrintReport();
    }
    return;
  }

  if (hbtest_uart_stream_enable != 0U)
  {
    status = HAL_UART_Receive(&huart1, hbtest_uart_rx, sizeof(hbtest_uart_rx), 0);
    if (status == HAL_OK)
    {
      HAL_UART_Transmit(&huart1, hbtest_uart_rx, sizeof(hbtest_uart_rx), 10);
    }

    for (uint32_t i = 0; i < sizeof(hbtest_uart_tx); ++i)
    {
      hbtest_uart_tx[i] = (uint8_t)(hbtest_uart_seed + i);
    }
    hbtest_uart_seed += sizeof(hbtest_uart_tx);
    HAL_UART_Transmit(&huart1, hbtest_uart_tx, sizeof(hbtest_uart_tx), 10);
  }

  if (hbtest_swo_stream_enable == 0U)
  {
    return;
  }

  uint32_t swo_count = hbtest_swo_stream_bytes_per_service;
  if (swo_count > 4096U)
  {
    swo_count = 4096U;
  }
  for (uint32_t i = 0; i < swo_count; ++i)
  {
    if (HBTest_SWO_WriteByte((uint8_t)(hbtest_swo_seed)) == 0U)
    {
      break;
    }
    hbtest_swo_seed++;
  }
}

static void HBTest_PB3_PulseBootMarker(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  __HAL_RCC_GPIOB_CLK_ENABLE();
  GPIO_InitStruct.Pin = GPIO_PIN_3;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  for (uint32_t i = 0; i < 256U; ++i)
  {
    HAL_GPIO_TogglePin(GPIOB, GPIO_PIN_3);
    for (volatile uint32_t delay = 0; delay < 20000U; ++delay)
    {
    }
  }
}

static void HBTest_PB3_DelayBit4800(void)
{
  uint32_t start = DWT->CYCCNT;
  uint32_t cycles = SystemCoreClock / 4800U;
  while ((DWT->CYCCNT - start) < cycles)
  {
  }
}

static void HBTest_PB3_WriteUartByte(uint8_t value)
{
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_3, GPIO_PIN_RESET);
  HBTest_PB3_DelayBit4800();
  for (uint32_t bit = 0; bit < 8U; ++bit)
  {
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_3, (value & (1U << bit)) != 0U ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HBTest_PB3_DelayBit4800();
  }
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_3, GPIO_PIN_SET);
  HBTest_PB3_DelayBit4800();
}

static void HBTest_PB3_GpioUart4800Test(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  const uint8_t pattern[] = {'H', 'B', 'S', 'W', 'O', '4', '8', '0', '0', '\r', '\n'};

  __HAL_RCC_GPIOB_CLK_ENABLE();
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->LAR = HBTEST_CORESIGHT_UNLOCK;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
  GPIO_InitStruct.Pin = GPIO_PIN_3;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_3, GPIO_PIN_SET);

  while (1)
  {
    for (uint32_t i = 0; i < sizeof(pattern); ++i)
    {
      HBTest_PB3_WriteUartByte(pattern[i]);
    }
    HAL_Delay(10);
  }
}

static void HBTest_SWO_Init(uint32_t baudrate)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  uint32_t swo_prescaler = 0U;

  __HAL_RCC_GPIOB_CLK_ENABLE();
  GPIO_InitStruct.Pin = GPIO_PIN_3;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF0_TRACE;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DBGMCU->CR |= DBGMCU_CR_DBG_TRACECKEN | DBGMCU_CR_DBG_CKD1EN | DBGMCU_CR_DBG_CKD3EN;
  if (baudrate != 0U)
  {
    swo_prescaler = (SystemCoreClock / baudrate) - 1U;
  }

  ITM->LAR = HBTEST_CORESIGHT_UNLOCK;
  DWT->LAR = HBTEST_CORESIGHT_UNLOCK;
  HBTEST_SWO_LAR = HBTEST_CORESIGHT_UNLOCK;
  HBTEST_SWTF_LAR = HBTEST_CORESIGHT_UNLOCK;

  ITM->TCR = 0U;
  ITM->TER = 0U;
  HBTEST_SWO_CODR = swo_prescaler;
  HBTEST_SWO_SPPR = 2U;
  HBTEST_SWTF_CTRL = 0x303U;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
  ITM->TPR = 0U;
  ITM->TCR = ITM_TCR_ITMENA_Msk | ITM_TCR_SYNCENA_Msk |
             ITM_TCR_DWTENA_Msk |
             (1UL << ITM_TCR_TraceBusID_Pos);
  ITM->TER = 0xFFFFFFFFUL;
  __DSB();
  __ISB();
}

static uint32_t HBTest_SWO_WriteByte(uint8_t value)
{
  if (((ITM->TCR & ITM_TCR_ITMENA_Msk) != 0UL) &&
      ((ITM->TER & 1UL) != 0UL) &&
      (HBTEST_ITM_STIM0_READY != 0UL))
  {
    HBTEST_ITM_STIM0_U8 = value;
    return 1U;
  }
  return 0U;
}

int __io_putchar(int ch)
{
  (void)HBTest_SWO_WriteByte((uint8_t)ch);
  return ch;
}

static void HBTest_SWO_WriteString(const char *text)
{
  (void)HAL_UART_Transmit(&huart1, (uint8_t *)text, (uint16_t)strlen(text), 100);
  if (hbtest_swo_stream_enable == 0U)
  {
    return;
  }
  while (*text != '\0')
  {
    uint32_t timeout = 100000U;
    while ((HBTest_SWO_WriteByte((uint8_t)*text) == 0U) && (timeout > 0U))
    {
      timeout--;
    }
    text++;
  }
}

static void HBTest_SWO_WriteHex8(uint8_t value)
{
  static const char hex[] = "0123456789ABCDEF";
  char out[3];

  out[0] = hex[(value >> 4) & 0x0FU];
  out[1] = hex[value & 0x0FU];
  out[2] = '\0';
  HBTest_SWO_WriteString(out);
}

static void HBTest_SWO_WriteHexNibble(uint8_t value)
{
  static const char hex[] = "0123456789ABCDEF";
  char out[2];

  out[0] = hex[value & 0x0FU];
  out[1] = '\0';
  HBTest_SWO_WriteString(out);
}

static void HBTest_SWO_WriteHex32(uint32_t value)
{
  for (int32_t shift = 28; shift >= 0; shift -= 4)
  {
    HBTest_SWO_WriteHexNibble((uint8_t)((value >> shift) & 0x0FU));
  }
}

static void HBTest_QSPI_PrintPin(const char *label, const HBTest_QspiPin *pin)
{
  HBTest_SWO_WriteString(label);
  HBTest_SWO_WriteString(pin->name);
}

static uint32_t HBTest_QSPI_IdMatches(const HBTest_QspiResult *result)
{
  return (result->id[0] == HBTEST_QSPI_EXPECTED_ID0) &&
         (result->id[1] == HBTEST_QSPI_EXPECTED_ID1) &&
         (result->id[2] == HBTEST_QSPI_EXPECTED_ID2);
}

static void HBTest_QSPI_PrintReport(void)
{
  HBTest_SWO_WriteString("\r\nQSCAN W25Q128 expected=EF4018 candidates=");
  HBTest_SWO_WriteHex8((uint8_t)(sizeof(hbtest_qspi_candidates) / sizeof(hbtest_qspi_candidates[0])));
  HBTest_SWO_WriteString("\r\n");

  for (uint32_t i = 0; i < (sizeof(hbtest_qspi_candidates) / sizeof(hbtest_qspi_candidates[0])); ++i)
  {
    const HBTest_QspiCandidate *candidate = &hbtest_qspi_candidates[i];
    const HBTest_QspiResult *result = &hbtest_qspi_results[i];

    HBTest_SWO_WriteString("QSCAN ");
    HBTest_SWO_WriteHex8((uint8_t)i);
    HBTest_SWO_WriteString(" ");
    HBTest_SWO_WriteString(candidate->name);
    HBTest_QSPI_PrintPin(" clk=", &candidate->clk);
    HBTest_QSPI_PrintPin(" ncs=", &candidate->ncs);
    HBTest_QSPI_PrintPin(" io0=", &candidate->io0);
    HBTest_QSPI_PrintPin(" io1=", &candidate->io1);
    HBTest_QSPI_PrintPin(" io2=", &candidate->io2);
    HBTest_QSPI_PrintPin(" io3=", &candidate->io3);
    HBTest_SWO_WriteString(" id=");
    HBTest_SWO_WriteHex8(result->id[0]);
    HBTest_SWO_WriteHex8(result->id[1]);
    HBTest_SWO_WriteHex8(result->id[2]);
    HBTest_SWO_WriteString(" st=");
    HBTest_SWO_WriteHex8((uint8_t)result->status);
    HBTest_SWO_WriteString(" sr1=");
    HBTest_SWO_WriteHex8(result->sr1);
    HBTest_SWO_WriteString(" sr2=");
    HBTest_SWO_WriteHex8(result->sr2);
    HBTest_SWO_WriteString(" qst=");
    HBTest_SWO_WriteHex8((uint8_t)result->quad_status);
    HBTest_SWO_WriteString(" q0=");
    for (uint32_t j = 0; j < sizeof(result->quad); ++j)
    {
      HBTest_SWO_WriteHex8(result->quad[j]);
    }
    HBTest_SWO_WriteString(" err=0x");
    HBTest_SWO_WriteHex32(result->error);
    HBTest_SWO_WriteString(" qerr=0x");
    HBTest_SWO_WriteHex32(result->quad_error);
    if (HBTest_QSPI_IdMatches(result) != 0U)
    {
      HBTest_SWO_WriteString(" MATCH");
    }
    HBTest_SWO_WriteString("\r\n");
  }
  HBTest_SWO_WriteString("QSCAN END\r\n");
}

static void HBTest_QSPI_Scan(void)
{
  for (uint32_t i = 0; i < (sizeof(hbtest_qspi_candidates) / sizeof(hbtest_qspi_candidates[0])); ++i)
  {
    hbtest_qspi_results[i] = HBTest_QSPI_ReadCandidate(&hbtest_qspi_candidates[i]);
  }
  HBTest_QSPI_PrintReport();
}

/* USER CODE END 4 */

 /* MPU Configuration */

void MPU_Config(void)
{
  MPU_Region_InitTypeDef MPU_InitStruct = {0};

  /* Disables the MPU */
  HAL_MPU_Disable();

  /** Initializes and configures the Region and the memory to be protected
  */
  MPU_InitStruct.Enable = MPU_REGION_ENABLE;
  MPU_InitStruct.Number = MPU_REGION_NUMBER0;
  MPU_InitStruct.BaseAddress = 0x0;
  MPU_InitStruct.Size = MPU_REGION_SIZE_4GB;
  MPU_InitStruct.SubRegionDisable = 0x87;
  MPU_InitStruct.TypeExtField = MPU_TEX_LEVEL0;
  MPU_InitStruct.AccessPermission = MPU_REGION_NO_ACCESS;
  MPU_InitStruct.DisableExec = MPU_INSTRUCTION_ACCESS_DISABLE;
  MPU_InitStruct.IsShareable = MPU_ACCESS_SHAREABLE;
  MPU_InitStruct.IsCacheable = MPU_ACCESS_NOT_CACHEABLE;
  MPU_InitStruct.IsBufferable = MPU_ACCESS_NOT_BUFFERABLE;

  HAL_MPU_ConfigRegion(&MPU_InitStruct);
  /* Enables the MPU */
  HAL_MPU_Enable(MPU_PRIVILEGED_DEFAULT);

}

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */

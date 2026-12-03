#ifndef APP_TASKS_H
#define APP_TASKS_H
void App_Init(void);
void App_SensorTask(void);
void App_StorageTask(void);
void App_UiTask(void);
void App_UartDmaIrq(void);
void App_UartTxDmaIrq(void);
#endif

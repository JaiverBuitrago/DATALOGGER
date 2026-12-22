#include "UsbTransport.h"

#include "main.h"
#include "ux_api.h"
#include "ux_hcd_stm32.h"
#include "ux_host_class_cdc_acm.h"

#include <string.h>

/* =========================================================
 * Static Buffer Sizes (Zero dynamic allocation)
 * ========================================================= */

#define USB_TRANSPORT_RX_RING_SIZE      512U
#define USB_TRANSPORT_TX_BUF_SIZE       256U
#define USB_TRANSPORT_RX_BLOCK_SIZE     64U
#define USB_TRANSPORT_RX_BLOCK_COUNT    4U

/* =========================================================
 * Static Buffers & State
 * ========================================================= */

static uint8_t s_usbRxRing[USB_TRANSPORT_RX_RING_SIZE];
static volatile uint16_t s_rxHead = 0U;
static volatile uint16_t s_rxTail = 0U;

static uint8_t s_usbRxRawBuf[USB_TRANSPORT_RX_BLOCK_SIZE * USB_TRANSPORT_RX_BLOCK_COUNT] __attribute__((aligned(4)));
static uint8_t s_usbTxBuf[USB_TRANSPORT_TX_BUF_SIZE] __attribute__((aligned(4)));

static UX_HOST_CLASS_CDC_ACM *s_cdcAcm = UX_NULL;
static UX_HOST_CLASS_CDC_ACM_RECEPTION s_cdcReception;

static volatile bool s_connected = false;
static volatile bool s_receptionActive = false;

static volatile bool s_txPending = false;
static volatile bool s_txDone = false;
static volatile bool s_txError = false;
static volatile bool s_linkError = false;
static volatile bool s_rxOverflow = false;
static volatile bool s_aborting = false;

#define USB_TRANSPORT_EP0_TIMEOUT_MS    500U

typedef enum {
    USB_LINE_CODING_IDLE = 0,
    USB_LINE_CODING_RUNNING
} UsbLineCodingState_t;

static UsbLineCodingState_t s_lineCodingState = USB_LINE_CODING_IDLE;
static uint32_t s_lineCodingStartTick = 0U;
static uint8_t s_lineCodingBuf[UX_HOST_CLASS_CDC_ACM_LINE_CODING_LENGTH] __attribute__((aligned(4)));

static UX_HOST_CLASS_CDC_ACM_LINE_CODING s_lineCoding = {
    .ux_host_class_cdc_acm_line_coding_dter = UX_HOST_CLASS_CDC_ACM_LINE_CODING_DEFAULT_RATE,
    .ux_host_class_cdc_acm_line_coding_stop_bit = UX_HOST_CLASS_CDC_ACM_LINE_CODING_DEFAULT_STOP_BIT,
    .ux_host_class_cdc_acm_line_coding_parity = UX_HOST_CLASS_CDC_ACM_LINE_CODING_DEFAULT_PARITY,
    .ux_host_class_cdc_acm_line_coding_data_bits = UX_HOST_CLASS_CDC_ACM_LINE_CODING_DEFAULT_DATA_BIT
};
static bool s_hasLineConfig = false;
static bool s_lineConfigPending = false;
static bool s_lineConfigDirty = false;

/* =========================================================
 * Internal Helpers & USBX Callbacks
 * ========================================================= */

static void UsbTransport_ApplyPendingLineCoding(void)
{
    if (!s_lineConfigPending || !UsbTransport_IsConnected())
    {
        return;
    }

    UX_HOST_CLASS_CDC_ACM *target = (s_cdcAcm->ux_host_class_cdc_acm_control != UX_NULL)
                                        ? s_cdcAcm->ux_host_class_cdc_acm_control
                                        : s_cdcAcm;

    if ((target == UX_NULL) ||
        (target->ux_host_class_cdc_acm_device == UX_NULL) ||
        (target->ux_host_class_cdc_acm_interface == UX_NULL))
    {
        return;
    }

    UX_DEVICE *device = target->ux_host_class_cdc_acm_device;
    UX_ENDPOINT *controlEndpoint = &device->ux_device_control_endpoint;
    UX_TRANSFER *transferRequest = &controlEndpoint->ux_endpoint_transfer_request;

    if (s_lineCodingState == USB_LINE_CODING_IDLE)
    {
        uint32_t primask = __get_PRIMASK();
        __disable_irq();

        if (device->ux_device_flags & UX_DEVICE_FLAG_LOCK)
        {
            if (primask == 0U)
            {
                __enable_irq();
            }
            return;
        }

        device->ux_device_flags |= UX_DEVICE_FLAG_LOCK;
        transferRequest->ux_transfer_request_flags |= UX_TRANSFER_FLAG_AUTO_DEVICE_UNLOCK;
        transferRequest->ux_transfer_request_flags &= ~UX_TRANSFER_FLAG_AUTO_WAIT;

        if (primask == 0U)
        {
            __enable_irq();
        }

        _ux_utility_long_put(s_lineCodingBuf + UX_HOST_CLASS_CDC_ACM_LINE_CODING_RATE,
                             s_lineCoding.ux_host_class_cdc_acm_line_coding_dter);
        *(s_lineCodingBuf + UX_HOST_CLASS_CDC_ACM_LINE_CODING_STOP_BIT) =
            (UCHAR)s_lineCoding.ux_host_class_cdc_acm_line_coding_stop_bit;
        *(s_lineCodingBuf + UX_HOST_CLASS_CDC_ACM_LINE_CODING_PARITY) =
            (UCHAR)s_lineCoding.ux_host_class_cdc_acm_line_coding_parity;
        *(s_lineCodingBuf + UX_HOST_CLASS_CDC_ACM_LINE_CODING_DATA_BIT) =
            (UCHAR)s_lineCoding.ux_host_class_cdc_acm_line_coding_data_bits;

        transferRequest->ux_transfer_request_endpoint = controlEndpoint;
        transferRequest->ux_transfer_request_data_pointer = s_lineCodingBuf;
        transferRequest->ux_transfer_request_requested_length = UX_HOST_CLASS_CDC_ACM_LINE_CODING_LENGTH;
        transferRequest->ux_transfer_request_function = UX_HOST_CLASS_CDC_ACM_REQ_SET_LINE_CODING;
        transferRequest->ux_transfer_request_type =
            UX_REQUEST_OUT | UX_REQUEST_TYPE_CLASS | UX_REQUEST_TARGET_INTERFACE;
        transferRequest->ux_transfer_request_value = 0U;
        transferRequest->ux_transfer_request_index =
            target->ux_host_class_cdc_acm_interface->ux_interface_descriptor.bInterfaceNumber;

        UX_TRANSFER_STATE_RESET(transferRequest);
        s_lineCodingStartTick = HAL_GetTick();
        s_lineCodingState = USB_LINE_CODING_RUNNING;
        s_lineConfigDirty = false;
    }

    if (s_lineCodingState == USB_LINE_CODING_RUNNING)
    {
        UINT state = _ux_host_stack_transfer_run(transferRequest);

        if (state == UX_STATE_NEXT)
        {
            s_lineCodingState = USB_LINE_CODING_IDLE;
            s_lineConfigPending = s_lineConfigDirty;
        }
        else if ((state == UX_STATE_EXIT) || (state == UX_STATE_ERROR))
        {
            s_lineCodingState = USB_LINE_CODING_IDLE;
            s_lineConfigPending = s_lineConfigDirty;
        }
        else if ((HAL_GetTick() - s_lineCodingStartTick) >= USB_TRANSPORT_EP0_TIMEOUT_MS)
        {
            (void)ux_host_stack_transfer_request_abort(transferRequest);

            uint32_t primask = __get_PRIMASK();
            __disable_irq();
            transferRequest->ux_transfer_request_state = UX_STATE_IDLE;
            transferRequest->ux_transfer_request_flags &=
                ~(UX_TRANSFER_FLAG_LOCK | UX_TRANSFER_FLAG_AUTO_DEVICE_UNLOCK);
            device->ux_device_flags &= ~UX_DEVICE_FLAG_LOCK;
            if (primask == 0U)
            {
                __enable_irq();
            }

            s_lineCodingState = USB_LINE_CODING_IDLE;
            s_lineConfigPending = s_lineConfigDirty;
        }
    }
}

static void UsbTransport_ReceptionCallback(UX_HOST_CLASS_CDC_ACM *cdcAcm,
                                           UINT status,
                                           UCHAR *receptionBuffer,
                                           ULONG receptionSize)
{
    (void)cdcAcm;

    if (status != UX_SUCCESS)
    {
        s_receptionActive = false;
        if (s_connected && !s_aborting)
        {
            s_linkError = true;
        }
        return;
    }

    if ((receptionBuffer != UX_NULL) && (receptionSize > 0U))
    {
        uint32_t primask = __get_PRIMASK();
        __disable_irq();

        for (ULONG i = 0U; i < receptionSize; i++)
        {
            uint16_t nextHead = (uint16_t)((s_rxHead + 1U) % USB_TRANSPORT_RX_RING_SIZE);
            if (nextHead == s_rxTail)
            {
                s_rxOverflow = true;
                break;
            }
            s_usbRxRing[s_rxHead] = receptionBuffer[i];
            s_rxHead = nextHead;
        }

        if (primask == 0U)
        {
            __enable_irq();
        }
    }

    /* Consume the USBX reception block immediately so head never collides with tail. */
    s_cdcReception.ux_host_class_cdc_acm_reception_data_tail =
        s_cdcReception.ux_host_class_cdc_acm_reception_data_head;
}

static void UsbTransport_WriteCallback(UX_HOST_CLASS_CDC_ACM *cdcAcm,
                                       UINT status,
                                       ULONG length)
{
    (void)cdcAcm;
    (void)length;

    s_txPending = false;
    s_txDone = true;
    s_txError = (status != UX_SUCCESS);

    if (s_txError && !s_aborting)
    {
        s_linkError = true;
    }
}

static UINT UsbTransport_HostChangeCallback(ULONG event,
                                            UX_HOST_CLASS *hostClass,
                                            VOID *instance)
{
    if (event == UX_DEVICE_INSERTION)
    {
        if ((hostClass != UX_NULL) &&
            (hostClass->ux_host_class_entry_function == _ux_host_class_cdc_acm_entry) &&
            (instance != UX_NULL))
        {
            UX_HOST_CLASS_CDC_ACM *cdcAcm = (UX_HOST_CLASS_CDC_ACM *)instance;

            if ((cdcAcm->ux_host_class_cdc_acm_interface != UX_NULL) &&
                (cdcAcm->ux_host_class_cdc_acm_interface->ux_interface_descriptor.bInterfaceClass ==
                 UX_HOST_CLASS_CDC_DATA_CLASS) &&
                (cdcAcm->ux_host_class_cdc_acm_bulk_in_endpoint != UX_NULL) &&
                (cdcAcm->ux_host_class_cdc_acm_bulk_out_endpoint != UX_NULL))
            {
                s_cdcAcm = cdcAcm;
                s_connected = true;
                s_receptionActive = false;
                s_rxHead = 0U;
                s_rxTail = 0U;
                s_rxOverflow = false;

                if (s_hasLineConfig)
                {
                    s_lineConfigPending = true;
                }
            }
        }
    }
    else if (event == UX_DEVICE_REMOVAL)
    {
        if ((instance != UX_NULL) && ((VOID *)s_cdcAcm == instance))
        {
            bool wasConnected = s_connected;

            s_cdcAcm = UX_NULL;
            s_connected = false;
            s_receptionActive = false;
            s_rxHead = 0U;
            s_rxTail = 0U;
            s_rxOverflow = false;
            s_lineCodingState = USB_LINE_CODING_IDLE;

            if (s_txPending)
            {
                s_txPending = false;
                s_txDone = true;
                s_txError = true;
            }

            if (wasConnected)
            {
                s_linkError = true;
            }
        }
    }

    return UX_SUCCESS;
}

/* =========================================================
 * Public API
 * ========================================================= */

bool UsbTransport_Init(void)
{
    UINT status;

    s_cdcAcm = UX_NULL;
    s_connected = false;
    s_receptionActive = false;
    s_txPending = false;
    s_txDone = false;
    s_txError = false;
    s_linkError = false;
    s_rxOverflow = false;
    s_aborting = false;
    s_rxHead = 0U;
    s_rxTail = 0U;
    s_lineConfigPending = false;
    s_lineConfigDirty = false;
    s_lineCodingState = USB_LINE_CODING_IDLE;
    s_lineCodingStartTick = 0U;
    memset(&s_cdcReception, 0, sizeof(s_cdcReception));

    status = ux_host_stack_initialize(UsbTransport_HostChangeCallback);
    if (status != UX_SUCCESS)
    {
        return false;
    }

    status = ux_host_stack_class_register(_ux_system_host_class_cdc_acm_name,
                                          _ux_host_class_cdc_acm_entry);
    if (status != UX_SUCCESS)
    {
        return false;
    }

    status = ux_host_stack_hcd_register(_ux_system_host_hcd_stm32_name,
                                        _ux_hcd_stm32_initialize,
                                        USB_DRD_BASE,
                                        (ULONG)&hhcd_USB_DRD_FS);
    if (status != UX_SUCCESS)
    {
        return false;
    }

    if (HAL_HCD_Start(&hhcd_USB_DRD_FS) != HAL_OK)
    {
        return false;
    }

    return true;
}

void UsbTransport_Process(void)
{
    (void)ux_host_stack_tasks_run();

    if (!UsbTransport_IsConnected())
    {
        return;
    }

    UsbTransport_ApplyPendingLineCoding();

    if (!s_receptionActive)
    {
        memset(&s_cdcReception, 0, sizeof(s_cdcReception));
        s_cdcReception.ux_host_class_cdc_acm_reception_block_size = USB_TRANSPORT_RX_BLOCK_SIZE;
        s_cdcReception.ux_host_class_cdc_acm_reception_data_buffer = s_usbRxRawBuf;
        s_cdcReception.ux_host_class_cdc_acm_reception_data_buffer_size = sizeof(s_usbRxRawBuf);
        s_cdcReception.ux_host_class_cdc_acm_reception_callback = UsbTransport_ReceptionCallback;

        s_receptionActive = true;
        if (ux_host_class_cdc_acm_reception_start(s_cdcAcm, &s_cdcReception) != UX_SUCCESS)
        {
            s_receptionActive = false;
        }
    }
}

bool UsbTransport_IsConnected(void)
{
    return s_connected &&
           (s_cdcAcm != UX_NULL) &&
           (s_cdcAcm->ux_host_class_cdc_acm_state == UX_HOST_CLASS_INSTANCE_LIVE);
}

void UsbTransport_ConfigureLine(uint32_t baudRate, uint32_t wordLength, uint32_t stopBits, uint32_t parity)
{
    s_lineCoding.ux_host_class_cdc_acm_line_coding_dter = baudRate;
    s_lineCoding.ux_host_class_cdc_acm_line_coding_data_bits = wordLength;
    s_lineCoding.ux_host_class_cdc_acm_line_coding_stop_bit = stopBits;
    s_lineCoding.ux_host_class_cdc_acm_line_coding_parity = parity;

    s_hasLineConfig = true;
    s_lineConfigPending = true;
    if (s_lineCodingState == USB_LINE_CODING_RUNNING)
    {
        s_lineConfigDirty = true;
    }

    UsbTransport_ApplyPendingLineCoding();
}

bool UsbTransport_WriteAsync(const uint8_t *data, uint16_t length)
{
    if (!UsbTransport_IsConnected() || (data == NULL) ||
        (length == 0U) || (length > USB_TRANSPORT_TX_BUF_SIZE) || s_txPending)
    {
        return false;
    }

    memcpy(s_usbTxBuf, data, length);

    (void)ux_host_class_cdc_acm_ioctl(s_cdcAcm,
                                      UX_HOST_CLASS_CDC_ACM_IOCTL_WRITE_CALLBACK,
                                      (VOID *)UsbTransport_WriteCallback);

    s_txPending = true;
    s_txDone = false;
    s_txError = false;

    UINT status = ux_host_class_cdc_acm_write_with_callback(s_cdcAcm, s_usbTxBuf, (ULONG)length);
    if (status != UX_SUCCESS)
    {
        s_txPending = false;
        s_txDone = false;
        s_txError = true;
        s_linkError = true;
        return false;
    }

    return true;
}

bool UsbTransport_PollTxDone(bool *outError)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();

    if (!s_txDone)
    {
        if (primask == 0U)
        {
            __enable_irq();
        }
        if (outError != NULL)
        {
            *outError = false;
        }
        return false;
    }

    s_txDone = false;
    bool err = s_txError;
    s_txError = false;

    if (primask == 0U)
    {
        __enable_irq();
    }

    if (outError != NULL)
    {
        *outError = err;
    }

    return true;
}

uint16_t UsbTransport_PopRx(uint8_t *dst, uint16_t maxLength)
{
    if ((dst == NULL) || (maxLength == 0U))
    {
        return 0U;
    }

    uint16_t count = 0U;
    uint32_t primask = __get_PRIMASK();
    __disable_irq();

    while ((count < maxLength) && (s_rxTail != s_rxHead))
    {
        dst[count++] = s_usbRxRing[s_rxTail];
        s_rxTail = (uint16_t)((s_rxTail + 1U) % USB_TRANSPORT_RX_RING_SIZE);
    }

    if (primask == 0U)
    {
        __enable_irq();
    }

    return count;
}

void UsbTransport_FlushRx(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();

    s_rxHead = 0U;
    s_rxTail = 0U;

    if (primask == 0U)
    {
        __enable_irq();
    }
}

void UsbTransport_Abort(void)
{
    s_aborting = true;

    if (s_cdcAcm != UX_NULL)
    {
        if (s_receptionActive)
        {
            (void)ux_host_class_cdc_acm_reception_stop(s_cdcAcm, &s_cdcReception);
            s_receptionActive = false;
        }

        if (s_txPending)
        {
            (void)ux_host_class_cdc_acm_ioctl(s_cdcAcm,
                                              UX_HOST_CLASS_CDC_ACM_IOCTL_ABORT_OUT_PIPE,
                                              UX_NULL);
            s_txPending = false;
        }
    }

    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    s_txDone = false;
    s_txError = false;
    s_aborting = false;
    if (primask == 0U)
    {
        __enable_irq();
    }
}

bool UsbTransport_ConsumeLinkError(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();

    bool err = s_linkError || s_rxOverflow;
    s_linkError = false;
    s_rxOverflow = false;

    if (primask == 0U)
    {
        __enable_irq();
    }

    return err;
}

/* =========================================================
 * USBX Standalone Port Primitives
 * ========================================================= */

ALIGN_TYPE _ux_utility_interrupt_disable(VOID)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    return (ALIGN_TYPE)primask;
}

VOID _ux_utility_interrupt_restore(ALIGN_TYPE flags)
{
    __set_PRIMASK((uint32_t)flags);
}

ULONG _ux_utility_time_get(VOID)
{
    return (ULONG)HAL_GetTick();
}

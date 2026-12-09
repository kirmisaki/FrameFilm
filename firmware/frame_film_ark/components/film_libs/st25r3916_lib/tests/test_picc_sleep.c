#include <assert.h>
#include <stdio.h>

#include "st25r3916_priv.h"
#include "picc_sleep_impl.h"

static struct st25r_dev device;
static bool lock_held;
static bool field_present;
static bool aux_read_ok;
static bool irq_asserted;
static int irq_checks;
static int steps;
static int gives;
static int waits;

void st25r_lock(st25r_handle_t h)
{
    assert(h == &device && !lock_held);
    lock_held = true;
}

void st25r_unlock(st25r_handle_t h)
{
    assert(h == &device && lock_held);
    lock_held = false;
}

bool st25r_reg_read8(st25r_handle_t h, uint16_t reg, uint8_t *value)
{
    assert(h == &device && lock_held && reg == ST25R_REG_AUX_DISPLAY);
    if (aux_read_ok) {
        *value = field_present ? ST25R_AUX_DISP_EFD_O : 0;
    }
    return aux_read_ok;
}

bool st25r_irq_asserted(st25r_handle_t h)
{
    assert(h == &device);
    assert(!device.emu.sleep_hold || lock_held);
    ++irq_checks;
    return irq_asserted;
}

void st25r_picc_step(st25r_handle_t h)
{
    assert(h == &device && lock_held);
    ++steps;
    irq_asserted = false;
}

int xSemaphoreGive(SemaphoreHandle_t sem)
{
    assert(sem == device.emu.irq_sem);
    ++gives;
    return 1;
}

int xSemaphoreTake(SemaphoreHandle_t sem, unsigned timeout)
{
    assert(sem == device.emu.irq_sem && timeout == 1000);
    assert(irq_asserted && device.emu.sleep_hold && steps == 0);
    ++waits;
    device.emu.stop = true;
    return 1;
}

void vTaskDelay(unsigned ticks)
{
    (void)ticks;
    assert(false);
}

void vTaskDelete(TaskHandle_t task)
{
    assert(task == NULL && device.emu.task == NULL);
}

int main(void)
{
    device.ready = true;
    device.cfg.pin_irq = 7;
    device.emu.irq_sem = &device;
    aux_read_ok = true;

    assert(!st25r_picc_wakeup_pending(&device));
    assert(st25r_picc_hold_for_sleep(&device) == ESP_ERR_INVALID_STATE);
    device.emu.running = true;
    device.reader_active = true;
    assert(st25r_picc_hold_for_sleep(&device) == ESP_ERR_INVALID_STATE);
    device.reader_active = false;

    field_present = true;
    assert(st25r_picc_wakeup_pending(&device));
    assert(st25r_picc_hold_for_sleep(&device) == ESP_ERR_NOT_FINISHED);
    field_present = false;
    irq_asserted = true;
    assert(st25r_picc_wakeup_pending(&device));
    assert(st25r_picc_hold_for_sleep(&device) == ESP_ERR_NOT_FINISHED && irq_asserted);
    irq_asserted = false;
    aux_read_ok = false;
    assert(st25r_picc_hold_for_sleep(&device) == ESP_FAIL && !device.emu.sleep_hold);
    aux_read_ok = true;

    assert(st25r_picc_hold_for_sleep(&device) == ESP_OK);
    irq_asserted = true;
    assert(st25r_picc_hold_for_sleep(&device) == ESP_OK);
    assert(st25r_picc_update(&device) == ESP_ERR_NOT_FINISHED && irq_asserted && steps == 0);
    int checks_before_worker = irq_checks;
    picc_task(&device);
    assert(waits == 1 && irq_checks == checks_before_worker && irq_asserted);
    device.emu.stop = false;

    st25r_picc_resume_from_sleep_hold(&device);
    st25r_picc_resume_from_sleep_hold(&device);
    assert(gives == 1);
    assert(st25r_picc_update(&device) == ESP_OK && !irq_asserted && steps == 1);
    puts("PICC sleep handoff tests passed");
    return 0;
}

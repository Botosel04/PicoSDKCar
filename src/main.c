#include <pico/stdlib.h>
#include "hardware/i2c.h"
#include "hardware/pwm.h"
#include "hardware/gpio.h"
#include "math.h"
#define DISPLAY_ON_ADDR 0x81
#define BASE_ADDR 0x70
#define SYSTEM_SETUP 0x21
#define ROW_INT_SET 0xA0
#define BRIGHTNESS_MAX      0xEF
#define PIN_EN 19
#define PIN_C 20
#define PIN_D 21
#define PIN_LED 25

const int min_speed = 40;
const int kp = 5, kd = 20, ki = 0.5, set_point = 20;
float last_error;
float integral;
float distance;
float history[5];
int index;
float average_distance;

const uint8_t digit_map[10][8] = {
    //Digit 0
    {0x6, 0x9, 0x9, 0x9, 0x9, 0x9, 0x9, 0x6},
    // Digit 1
    {0x2, 0x6, 0x2, 0x2, 0x2, 0x2, 0x2, 0x7},
    // Digit 2:
    {0xE, 0x1, 0x1, 0x7, 0x8, 0x8, 0x8, 0xF},
    // Digit 3:
    {0xE, 0x1, 0x1, 0x6, 0x1, 0x1, 0x1, 0xE},
    // Digit 4:
    {0x2, 0x6, 0xA, 0xA, 0xF, 0x2, 0x2, 0x2},
    // Digit 5:
    {0xF, 0x8, 0x8, 0xE, 0x1, 0x1, 0x1, 0xE},
    // Digit 6:
    {0x6, 0x8, 0x8, 0xE, 0x9, 0x9, 0x9, 0x6},
    // Digit 7:
    {0xF, 0x1, 0x1, 0x2, 0x2, 0x4, 0x4, 0x4},
    // Digit 8:
    {0x6, 0x9, 0x9, 0x6, 0x9, 0x9, 0x9, 0x6},
    // Digit 9:
    {0x6, 0x9, 0x9, 0x7, 0x1, 0x1, 0x1, 0x6}
};


void displayNumber(int n){
    if (n < 0)
        return;
    if(n > 99)
        n = 99;
    int tens_digit = n / 10;
    int ones_digit = n % 10;

    uint8_t display_data[17];
    display_data[0] = 0x00;

    const uint8_t *tens_pattern = digit_map[tens_digit];
    const uint8_t *ones_pattern = digit_map[ones_digit];

    for(int i = 0; i < 8; i++){
        uint8_t row_data = (tens_pattern[i] << 4) | ones_pattern[i];

        display_data[(2 * i) + 1] = row_data;
        display_data[(2 * i) + 2] = 0x00;
    }

    i2c_write_blocking(i2c_default, BASE_ADDR, display_data, sizeof(display_data), 0);

}

void setup_trigger(){
    gpio_set_function(28, GPIO_FUNC_PWM);
    uint slice_trigger = pwm_gpio_to_slice_num(28);
    pwm_set_clkdiv(slice_trigger, 125);
    pwm_set_wrap(slice_trigger, 60000);
    pwm_set_chan_level(slice_trigger, 0, 10);
    pwm_set_enabled(slice_trigger, true);
}

void setup_echo(){
    gpio_set_function(27, GPIO_FUNC_PWM);
    uint echo_trigger = pwm_gpio_to_slice_num(27);
    pwm_set_clkdiv(echo_trigger, 125);
    pwm_set_wrap(echo_trigger, 0xFFFF);
    pwm_set_clkdiv_mode(echo_trigger, PWM_DIV_B_HIGH);
    pwm_set_enabled(echo_trigger, true);
}

void setup_motor(){
    gpio_set_function(PIN_EN, GPIO_FUNC_PWM);
    uint motor_trigger = pwm_gpio_to_slice_num(PIN_EN);
    pwm_set_wrap(motor_trigger, 12500);
    pwm_set_chan_level(motor_trigger, pwm_gpio_to_channel(PIN_EN), 0);
    pwm_set_enabled(motor_trigger, true);
    gpio_init(PIN_C);
    gpio_init(PIN_D);
    gpio_set_dir(PIN_C, GPIO_OUT);
    gpio_set_dir(PIN_D, GPIO_OUT);
}

void run_motor(bool dir, int speed){
    if (dir){
        gpio_put(PIN_C, 1);
        gpio_put(PIN_D, 0);
    }
    else{
        gpio_put(PIN_C, 0);
        gpio_put(PIN_D, 1);
    }
    uint motor_trigger = pwm_gpio_to_slice_num(PIN_EN);
    uint a = pwm_gpio_to_channel(PIN_EN);
    pwm_set_chan_level(motor_trigger, pwm_gpio_to_channel(PIN_EN), 125 * speed);

}

void adjust_speed(){
    float error = average_distance - set_point;
    float P = kp * error;
    float D = kd * (error - last_error);
    last_error = error;
    integral += error;
    if(integral > 1000) integral = 1000;
    else if(integral < -1000) integral = -1000;
    float I = ki * integral;
    float output = P + D + I;
    if (output < -100)
        output = -100;
    else if (output > 100)
        output = 100;
    //output = min(output, 100);
    //output = max(output, -100);
    // if(output > 0 && output < min_speed) output = min_speed;
    // if(output < 0 && output > -min_speed) output = -min_speed;
    // if (output < 0)
    //     run_motor(0, output * -1);
    // else
    //     run_motor(1, output);
    if (output > 1) {
        output = output + min_speed;
    }
    else if (output < -1) {
        output = output - min_speed;
    }
    else {
        output = 0;
    }

    if (output > 100) output = 100;
    if (output < -100) output = -100;

    if (output < 0)
        run_motor(0, output * -1);
    else
        run_motor(1, output);
}

void gpio_callback(uint gpio, uint32_t event_mask)
{
    if(gpio == 27 && event_mask == GPIO_IRQ_EDGE_FALL){
        uint slice_num = pwm_gpio_to_slice_num(27);
        uint16_t high_level_time = pwm_get_counter(slice_num);

        distance = ((float)high_level_time * 0.034) / 2;

        pwm_set_counter(slice_num, 0);

        history[index] = distance;
        index = (index + 1) % 5;
        float sum = 0;
        for(int i = 0; i < 5; i++)
            sum += history[i];

        average_distance = sum / 5;

    }
}
void init(void)
{
    stdio_init_all();

    gpio_init(PIN_LED);
    gpio_set_dir(PIN_LED, GPIO_OUT);
    uint8_t command[] = {SYSTEM_SETUP, ROW_INT_SET, BRIGHTNESS_MAX,   DISPLAY_ON_ADDR};
    i2c_init(i2c_default, 100 * 1000);
    gpio_set_function(0, GPIO_FUNC_I2C);
    gpio_set_function(1, GPIO_FUNC_I2C);
    gpio_pull_up(0);
    gpio_pull_up(1);

    setup_trigger();
    setup_echo();
    setup_motor();

    gpio_set_irq_enabled_with_callback(27, GPIO_IRQ_EDGE_FALL, true, &gpio_callback);
}

void loop(void)
{
    displayNumber((int)average_distance);
    adjust_speed();

    if(fabs(average_distance - set_point) <= 2.0)
        gpio_put(PICO_DEFAULT_LED_PIN, 1);
    else
        gpio_put(PICO_DEFAULT_LED_PIN, 0);
}

int main()
{
    init();
    while(true){
        int c = getchar_timeout_us(0);
        if(c == 's' || c == 'S'){
            print('Start received');
            break;
        }
        displayNumber(67);
        sleep_ms(100);
    }

    sleep_ms(500);
    while (1) {
        loop();
    }
}

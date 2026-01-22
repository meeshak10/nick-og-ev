// Define wire ports
#include <Encoder.h>
#define ENCA 2
#define ENCB 3
#define BUTTON 12

#define INT1 8
#define INT2 7
#define MOTOR 9

//#define MAX_OUT 77
#define MIN_OUT 75


int button_state = 0;
int last_button_state = 0;
int times_pressed = 0;


double target_distance = 10 * (1000);

double target_time = 20;

double MAX_OUT = -57.57563 * target_time + 534.21127;

// MAX_OUT / POWER EQUATIONS FOR TIME
// ~7m:    power = -77.999493 * target_time + 547.38694
// ~8m:    power = -63.39614 * target_time + 506.34919
// ~9m:    power = -65.16556 * target_time + 538.85915
// ~10m:   power = -57.57563 * target_time + 534.21127

double range = -0.0265 * target_distance + 470;
// judah = -0.0265, int: 364
double wheel_diameter = 35.1;

double kp = 1;
double ki = 0.0;
double kd = 0.0;


// Encoder
Encoder enc(ENCA, ENCB);


// wheel to rotations
double cpwr = 211.2;
double wheel_c = (PI * wheel_diameter);


// Returns the rotations needed for a distance (millimeters)
double distance2count(double distance) {
 return distance * (cpwr / wheel_c);
}


// Returns the distance traveled (millimeters) in rotations
double count2distance(double count) {
 return count / (cpwr / wheel_c);
}


// Code to run the car
void run(double distance) {
  enc.write(0);

  double error_sum = 0;
  double last_time = 0;
  double last_error = 0;
  double encoder_change = 0;

  double error = distance;
  double error_percent = 0;
  double dt = 0;
  double error_change = 0;
  double proportional = 0;
  double intergral = 0;
  double derivative = 0;
  double output = 0;

  while (!(error < range && error > -range)) {
    
    error = target_distance - count2distance(enc.read());
    error_percent = (error / target_distance) * MAX_OUT;

    dt = millis() - last_time;
    last_time = millis();

    error_change = (error_percent - last_error) / dt;
    last_error = error_percent;

    error_sum += error_percent * dt;

    proportional = kp * error_percent;
    intergral = ki * error_sum;
    derivative = kd * error_change;

    output = proportional + intergral + derivative;

    Serial.println(output);

    set_motor(output);
  }

  set_motor(0);
}

void set_motor(double value) {
  if (abs(value) > MAX_OUT) {
    value = (value/abs(value)) * MAX_OUT;
  } else if (abs(value) < MIN_OUT) {
    value = (value/abs(value)) * MIN_OUT;
    analogWrite(MOTOR, value);
  }

  if (value >= 0) {
    digitalWrite(INT1, LOW);
    digitalWrite(INT2, HIGH);
    analogWrite(MOTOR, value);
  } else {
    digitalWrite(INT1, HIGH);
    digitalWrite(INT2, LOW);
    analogWrite(MOTOR, abs(value));
  }
}


// Defining input and output for various parts
void setup() {
 Serial.begin(9600);
 pinMode(ENCA, INPUT);
 pinMode(ENCB, INPUT);
 pinMode(INT1, OUTPUT);
 pinMode(INT2, OUTPUT);
 pinMode(MOTOR, OUTPUT);
 pinMode(BUTTON, INPUT_PULLUP);
}


// Button loop
void loop() {

 button_state = !digitalRead(BUTTON); // get if button pressed
 if (button_state == HIGH && last_button_state == LOW) {
   times_pressed++; // if pressed change how many times pressed
 }
 if (times_pressed == 1) {
   delay(0); // DELAY HERE TO GET CLOSER TO TARGET TIME
   run(target_distance);
   times_pressed = 0;
 }

 last_button_state = button_state;

 delay(50);
}
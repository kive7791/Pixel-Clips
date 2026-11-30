#pragma once
bool tiltBegin();
float tiltValue();
void tiltRequestCalibration();
int tiltTakeGesture();  // 0=none, 1=NOD, 2=SHAKE

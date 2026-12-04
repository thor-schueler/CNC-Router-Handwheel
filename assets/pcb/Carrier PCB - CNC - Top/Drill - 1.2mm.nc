(Drill - 1.2mm)
(T6 D=1.25 CR=0. TAPER=118deg - ZMIN=-2.046 - drill)
G90
(-Attention- Property Safe Retracts is set to Clearance Height.)
(Ensure the clearance height will clear the part and or fixtures.)
(Raise the Z-axis to a safe height before starting the program.)

(Drill 1.2mm)
T6 M6 (drill D=1.25)
S7000 M3
G61
G90 G94
G54
G43 H6
G0 X8.427 Y30.106
Z15.
G0 Z5.
G98 G81 X8.427 Y30.106 Z-2.046 R5. F1000
X6.114 Y10.45
G80
X5.001 Y5.001 Z5.
G81 X5.001 Y5.001 Z-2.046 R4.93 F1000
G80
X6.114 Y22.49 Z5.
G81 X6.114 Y22.49 Z-2.046 R5. F1000
X8.427 Y37.116
G80
X5. Y80. Z5.
G81 X5. Y80. Z-2.046 R4.93 F1000
X109.999 Y80.003
X109.997 Y5.003
G80
Z15.
M5
M30

(Drill - 0.9mm)
(Machine)
(  vendor: Imagination To Reality)
(  model: W42)
(  description: i2R - W.42)
(T4 D=0.9 CR=0. TAPER=118deg - ZMIN=-2.01 - drill)
G90
(-Attention- Property Safe Retracts is set to Clearance Height.)
(Ensure the clearance height will clear the part and or fixtures.)
(Raise the Z-axis to a safe height before starting the program.)

(Drill 0.9mm)
T4 M6 (drill D=0.9)
S10000 M3
G61
G90 G94
G54
G43 H4
G0 X36.496 Y58.467
Z15.
G0 Z5.
G98 G81 X36.496 Y58.467 Z-2.01 R5. F1000
X33.956
X31.416
X28.876
X18.907 Y58.235
X21.447
X23.987
X39.036 Y58.467
X41.576
X52.071 Y56.551
Y54.011
Y51.471
Y48.931
Y46.391
Y43.851
Y41.311
Y38.771
Y36.231
Y33.691
Y31.151
Y28.611
Y26.071
Y23.531
X48.18 Y7.921
X45.64
X43.1
X40.56
X38.02
X35.48
X32.94
X30.4
X27.86
X25.32
X22.78
X20.24
X17.7
X15.16
X11.35 Y15.287
Y17.827
G80
Z15.
M5
M30

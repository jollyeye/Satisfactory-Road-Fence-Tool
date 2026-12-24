# Renders the barrier post straight from the mod's C++ (Source/RoadMaker/Private/Buildables/RMBarrierModel.cpp), outside
# the game. Linux, needs g++, numpy and OpenCV: python3 preview.py  ->  preview.png (the three detail levels)
import subprocess
from shot import *

SRC = "../../../../Source/RoadMaker/Private"
subprocess.run(["gcc", "-O3", "-march=native", "-ffast-math", "-w", "-o", "pt", "pt.c", "-lm", "-lpthread"], check=True)
subprocess.run(["g++", "-std=c++20", "-O2", "-Ishim", "-I" + SRC, SRC + "/Buildables/RMBarrierModel.cpp", "shim/main.cpp", "-o", "model"], check=True)
ims = []
for name, args in (("full", []), ("medium", ["1"]), ("low", ["2"])):
    subprocess.run(["./model", name + ".bin"] + args, check=True)
    M = Mesh(); M.t = list(np.fromfile(name + ".bin", np.float32).reshape(-1, 25)); arm(M, 740); ground(M)
    render(M, "x", 800, 800, 60, (255, 190, 150), (0, 18, 58), 32, "closed", lens=(.02, .75, 1.))
    ims.append(cv2.imread("x.png"))
cv2.imwrite("preview.png", np.hstack(ims))

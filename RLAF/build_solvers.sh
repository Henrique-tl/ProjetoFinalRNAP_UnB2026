#!/bin/bash
# Builds the two Glucose versions used in this project:
#   glucose          -> original Glucose (pure baseline)
#   glucose_weighted -> Glucose with RLAF weights + ImitSAT hook

cd solvers/glucose/simp
make clean
make rs
cd ../../..

cd solvers/glucose_weighted/simp
make clean
make rs
cd ../../..

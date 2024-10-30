#!/opt/homebrew/bin/python3
from os import system

nums = input()
s = f'nums = [{nums}]; h=plot(nums); waitfor(h);'
system(f'echo \"{s}\" | octave -q')

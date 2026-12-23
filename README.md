# Cerminality - fast & minimal port of kitty terminal by Kovid Goyal
<img width="1307" height="181" alt="image" src="https://github.com/user-attachments/assets/ced3a57c-ee23-44bc-910c-08d15693b885" />

# A little bit of info
This terminal is fully rewritten to support Windows, if you want to compile the terminal yourself, here is the step by step.

1. Get the tools:
   make mingw-w64-ucrt-x86_64-gcc unzip

2. Download the source.zip or source.tar.gz from distribution folder and open it.

3. Go into the unpacked directory and run the following command to compile:
   make CC=x86_64-w64-mingw32-gcc

4. The .exe file will appear in the same directory you compiled it in, transfer it to a Windows machine and enjoy!

# 赫普OS 64位引导器 Makefile

AS = as
LD = ld
OBJCOPY = objcopy

# 编译选项
ASFLAGS = --32
LDFLAGS = -m elf_i386 -Ttext 0x8000 --oformat binary

# 目标
TARGET = stage2_64.bin
SOURCE = stage2_64.S

all: $(TARGET)

# P1 测试：无 VBE 固件模拟（BIOS 文本模式 + 完整字库）
bad-vbe:
	$(AS) $(ASFLAGS) --defsym BAD_VBE=1 -o stage2_badvbe.o $(SOURCE)
	$(LD) $(LDFLAGS) -o stage2_64_badvbe.bin stage2_badvbe.o
	@echo "  [BUILD] stage2_64_badvbe.bin (BAD_VBE test)"

$(TARGET): $(SOURCE)
	$(AS) $(ASFLAGS) -o stage2_64.o $(SOURCE)
	$(LD) $(LDFLAGS) -o $(TARGET) stage2_64.o
	@echo "  [BUILD] $(TARGET) ($(shell wc -c < $(TARGET)) bytes)"

clean:
	rm -f stage2_64.o $(TARGET)

.PHONY: all clean

# cJSON 1.7.19

来源：https://github.com/DaveGamble/cJSON/tree/v1.7.19

本地保存原始cJSON.c/cJSON.h及MIT许可证，独立于SDK和其他应用。仅可选HID目标使用，编译时定义CJSON_NESTING_LIMIT=16，公共App/HAL头不传播cJSON类型。上层进一步限制请求为最多16个字段的平面对象，拒绝重复键、嵌入NUL及非法UTF-8，不接受任意JSON到平台透传。未修改上游源代码。

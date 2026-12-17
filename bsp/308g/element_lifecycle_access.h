#ifndef BSP_308G_ELEMENT_LIFECYCLE_ACCESS_H
#define BSP_308G_ELEMENT_LIFECYCLE_ACCESS_H

namespace bsp_308g {
namespace detail {

// 仅取得基类protected虚函数的成员指针，不创建该派生类、不转换实际对象类型。
// 成员指针应用于原Element引用，保留虚派发，且绝不遍历输出连接。
// 用模板隔离SDK头依赖，也允许软件替身验证相同的访问与调用路径。
// Element须提供protected/public bool start()/stop()，且不是final类。
template<class Element>
class element_lifecycle_access : public Element {
public:
    static bool start_one(Element& element)
    {
        bool (Element::*method)() = &element_lifecycle_access::start;
        return (element.*method)();
    }

    static bool stop_one(Element& element)
    {
        bool (Element::*method)() = &element_lifecycle_access::stop;
        return (element.*method)();
    }

private:
    // 该类型仅用于编译期成员访问，禁止构造或意外用作真正的SDK节点。
    element_lifecycle_access() = delete;
};

}
}
#endif

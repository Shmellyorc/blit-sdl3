#include <metal_stdlib>
using namespace metal;

kernel void main0(device uint *output_data [[buffer(0)]], uint index [[thread_position_in_grid]])
{
    output_data[index] = 9u + index * 7u;
}

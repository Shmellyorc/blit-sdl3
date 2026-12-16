RWStructuredBuffer<uint> output_data : register(u0, space1);

[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    output_data[id.x] = 9u + id.x * 7u;
}

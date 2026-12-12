technique new_seafoam
{
    pass p0
    {
        CullMode = CW;
        ColorVertex = true;
        AlphaTestEnable = true;
        AlphaBlendEnable = true;
        SrcBlend = srcalpha;
        DestBlend = invsrcalpha;
        AlphaRef = 0x0;
        ZWriteEnable = false;

        Lighting = false;
        ColorOp[0] = modulate;
        ColorArg1[0] = texture;
        ColorArg2[0] = diffuse;

        AlphaOp[0] = modulate;
        AlphaArg1[0] = texture;
        AlphaArg2[0] = current;

        ColorOp[1] = disable;
    }
}

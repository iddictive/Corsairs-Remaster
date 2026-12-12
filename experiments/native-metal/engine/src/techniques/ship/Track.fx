technique ShipTrack
{
    pass p0
    {
        ZWriteEnable = false;
        CullMode = none;
        AlphaBlendEnable = true;
        AlphaTestEnable = false;

        SrcBlend = srcalpha;
        DestBlend = invsrcalpha;

        Lighting = false;
        ColorOp[0] = modulate;
        ColorArg1[0] = texture;
        ColorArg2[0] = diffuse;

        AlphaOp[0] = modulate;
        AlphaArg1[0] = texture;
        AlphaArg2[0] = diffuse;

        ColorOp[1] = disable;
    }
}

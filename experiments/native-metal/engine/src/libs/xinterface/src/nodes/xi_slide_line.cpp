#include "xi_slide_line.h"

CXI_SLIDELINE::CXI_SLIDELINE()
{
    m_idTexLine = -1;
    m_idTexSelLine = -1;
    m_idTexPointer = -1;
    m_idVBuf = -1;
    m_nNodeType = NODETYPE_SLIDELINE;
    m_bMouseSelect = true;
    m_bDoChangeSlider = false;
}

CXI_SLIDELINE::~CXI_SLIDELINE()
{
    ReleaseAll();
}

void CXI_SLIDELINE::Draw(bool bSelected, uint32_t Delta_Time)
{
    if (m_bUse)
    {
        if (m_idVBuf >= 0)
        {
            DoMouseControl();

            uint32_t dwOldTF;
            m_rs->GetRenderState(storm_render::RenderTextureFactor, &dwOldTF);

            if (m_bSelected)
                m_rs->SetRenderState(storm_render::RenderTextureFactor, 0xFF808080);
            else
                m_rs->SetRenderState(storm_render::RenderTextureFactor, m_dwDisableColor);

            if (m_idTexLine >= 0 && m_idTexSelLine >= 0)
            {
                if (bSelected)
                    m_rs->TextureSet(0, m_idTexSelLine);
                else
                    m_rs->TextureSet(0, m_idTexLine);
                m_rs->DrawPrimitive(storm_render::PrimitiveTriangleStrip, m_idVBuf, sizeof(XI_ONLYONETEX_VERTEX), 0, 2,
                                    "iBlindPictures");
            }

            if (m_idTexPointer >= 0)
            {
                m_rs->TextureSet(0, m_idTexPointer);
                m_rs->DrawPrimitive(storm_render::PrimitiveTriangleStrip, m_idVBuf, sizeof(XI_ONLYONETEX_VERTEX), 4, 2,
                                    "iBlindPictures");
            }

            m_rs->SetRenderState(storm_render::RenderTextureFactor, dwOldTF);
            if (m_defaultDetent.enabled())
                DrawDefaultDetent();
        }
    }
}

void CXI_SLIDELINE::DrawDefaultDetent()
{
    const float x = DefaultCenter();
    const float y = static_cast<float>(m_rect.bottom);
    const float left = std::max(x - m_defaultDetent.radius, static_cast<float>(m_rect.left) + 1.f);
    const float right = std::min(x + m_defaultDetent.radius, static_cast<float>(m_rect.right) - 1.f);

    // The short rail is the clickable snap area. Its two-tone center notch
    // stays visible below the track even when the thumb is on the default.
    constexpr uint32_t shadow = 0xff000000;
    constexpr uint32_t ink = 0xffffffff;
    XI_NOTEX_VERTEX vertices[24];
    int n = 0;
    const auto quad = [&vertices, &n](float l, float t, float r, float b, uint32_t color) {
        vertices[n++] = {{l, t, 1.f}, color};
        vertices[n++] = {{l, b, 1.f}, color};
        vertices[n++] = {{r, t, 1.f}, color};
        vertices[n++] = {{r, t, 1.f}, color};
        vertices[n++] = {{l, b, 1.f}, color};
        vertices[n++] = {{r, b, 1.f}, color};
    };
    quad(left - 1.f, y + 1.f, right + 1.f, y + 4.f, shadow);
    quad(x - 2.f, y, x + 2.f, y + 6.f, shadow);
    quad(left, y + 2.f, right, y + 3.f, ink);
    quad(x - 1.f, y + 1.f, x + 1.f, y + 5.f, ink);
    m_rs->TextureSet(0, 0);
    m_rs->DrawPrimitiveUP(storm_render::PrimitiveTriangleList, XI_NOTEX_FVF, 8, vertices,
                          sizeof(XI_NOTEX_VERTEX), "iRectangle");
}

float CXI_SLIDELINE::PointerLeftAt(int32_t value) const
{
    const auto left = static_cast<float>(m_rect.left + m_nBaseLeft - m_nPointerLeft);
    const auto right = static_cast<float>(m_rect.right - m_nBaseLeft + m_nPointerLeft - m_nPointerWidth);
    return left + (right - left) / m_nGrateQuantity * value;
}

float CXI_SLIDELINE::DefaultCenter() const
{
    return PointerLeftAt(m_defaultDetent.index(m_nGrateQuantity)) + m_nPointerWidth * .5f;
}

bool CXI_SLIDELINE::IsDefaultMarkHit(float x, float y) const
{
    return m_defaultDetent.enabled() && y >= m_rect.bottom && y <= m_rect.bottom + 6 &&
           m_defaultDetent.contains(x, DefaultCenter());
}

bool CXI_SLIDELINE::Init(INIFILE *ini1, const char *name1, INIFILE *ini2, const char *name2, VDX9RENDER *rs,
                         XYRECT &hostRect, XYPOINT &ScreenSize)
{
    if (!CINODE::Init(ini1, name1, ini2, name2, rs, hostRect, ScreenSize))
        return false;
    return true;
}

void CXI_SLIDELINE::ReleaseAll()
{
    TEXTURE_RELEASE(m_rs, m_idTexLine);
    TEXTURE_RELEASE(m_rs, m_idTexSelLine);
    TEXTURE_RELEASE(m_rs, m_idTexPointer);
    VERTEX_BUFFER_RELEASE(m_rs, m_idVBuf);
}

int CXI_SLIDELINE::CommandExecute(int wActCode)
{
    if (m_bUse)
    {
        switch (wActCode)
        {
        case ACTION_ACTIVATE:
            if (m_defaultDetent.enabled())
                SetNewValue(m_defaultDetent.index(m_nGrateQuantity));
            break;
        case ACTION_LEFTSTEP:
            SetNewValue(m_nCurValue - 1);
            break;
        case ACTION_SPEEDLEFT:
            SetNewValue(m_defaultDetent.step(m_nCurValue, std::max(0, m_nCurValue - m_nSpeedSlide), m_nGrateQuantity));
            break;
        case ACTION_RIGHTSTEP:
            SetNewValue(m_nCurValue + 1);
            break;
        case ACTION_SPEEDRIGHT:
            SetNewValue(m_defaultDetent.step(m_nCurValue, std::min(m_nGrateQuantity, m_nCurValue + m_nSpeedSlide),
                                             m_nGrateQuantity));
            break;
        }
    }
    return -1;
}

bool CXI_SLIDELINE::IsClick(int buttonID, int32_t xPos, int32_t yPos)
{
    return (xPos >= m_rect.left && xPos <= m_rect.right && yPos >= m_rect.top && yPos <= m_rect.bottom) ||
           IsDefaultMarkHit(xPos, yPos);
}

void CXI_SLIDELINE::MouseThis(float fX, float fY)
{
}

void CXI_SLIDELINE::ChangePosition(XYRECT &rNewPos)
{
    m_rect = rNewPos;

    auto *const pv = static_cast<XI_ONLYONETEX_VERTEX *>(m_rs->LockVertexBuffer(m_idVBuf));
    if (pv)
    {
        pv[0].pos.x = pv[1].pos.x = static_cast<float>(m_rect.left);
        pv[2].pos.x = pv[3].pos.x = static_cast<float>(m_rect.right);
        pv[0].pos.y = pv[2].pos.y = static_cast<float>(m_rect.top);
        pv[1].pos.y = pv[3].pos.y = static_cast<float>(m_rect.bottom);

        const auto left = PointerLeftAt(m_nCurValue);

        pv[4].pos.x = pv[5].pos.x = left;
        pv[6].pos.x = pv[7].pos.x = left + m_nPointerWidth;
        pv[4].pos.y = pv[6].pos.y = static_cast<float>(m_rect.top + m_rect.bottom - m_nPointerHeight) / 2.f;
        pv[5].pos.y = pv[7].pos.y = static_cast<float>(m_rect.top + m_rect.bottom + m_nPointerHeight) / 2.f;

        m_rs->UnLockVertexBuffer(m_idVBuf);
    }
}

void CXI_SLIDELINE::SaveParametersToIni()
{
    char pcWriteParam[2048];

    auto pIni = fio->OpenIniFile(ptrOwner->m_sDialogFileName.c_str());
    if (!pIni)
    {
        core.Trace("Warning! Can`t open ini file name %s", ptrOwner->m_sDialogFileName.c_str());
        return;
    }

    // save position
    sprintf_s(pcWriteParam, sizeof(pcWriteParam), "%d,%d,%d,%d", m_rect.left, m_rect.top, m_rect.right, m_rect.bottom);
    pIni->WriteString(m_nodeName, "position", pcWriteParam);
}

void CXI_SLIDELINE::DoMouseControl()
{
    if (!m_bClickable || !m_bSelected || m_bLockedNode)
        return;
    CONTROL_STATE cs;
    core.Controls->GetControlState("ILClick", cs);
    const auto fmp = ptrOwner->GetMousePoint();
    if (cs.state == CST_ACTIVATED)
    {
        if (fmp.x < m_rect.left)
            return;
        if (fmp.x > m_rect.right)
            return;

        const auto ftop = (m_rect.bottom + m_rect.top - m_nPointerHeight) / 2.f;
        if ((fmp.y < ftop || fmp.y > ftop + m_nPointerHeight) && !IsDefaultMarkHit(fmp.x, fmp.y))
            return;

        m_bDoChangeSlider = true;
    }
    if (cs.state == CST_INACTIVATED || (m_defaultDetent.enabled() && cs.state != CST_ACTIVE && cs.state != CST_ACTIVATED))
    {
        m_bDoChangeSlider = false;
    }

    if (m_bDoChangeSlider)
    {
        if (m_defaultDetent.enabled())
        {
            const float half = m_nPointerWidth * .5f;
            SetNewValue(m_defaultDetent.drag(fmp.x, PointerLeftAt(0) + half, PointerLeftAt(m_nGrateQuantity) + half,
                                             DefaultCenter(), m_nGrateQuantity));
            return;
        }
        if (fmp.x < m_rect.left + m_nBaseLeft)
        {    
            SetNewValue(m_nCurValue - 1);
        }    
        else if (fmp.x > m_rect.right - m_nBaseLeft)
        {    
            SetNewValue(m_nCurValue + 1);
        }    
        else
        {    
            SetNewValue(static_cast<int32_t>((fmp.x - m_rect.left - m_nBaseLeft) /
                                          (m_rect.right - m_rect.left - m_nBaseLeft - m_nBaseLeft) * m_nGrateQuantity));
        }
    }
}

uint32_t CXI_SLIDELINE::MessageProc(int32_t msgcode, MESSAGE &message)
{
    switch (msgcode)
    {
    case 0: // Set slide to new value
    {
        SetNewValue(m_defaultDetent.quantize(message.Float(), m_nGrateQuantity));
    }
    break;
    case 1: //
    {
        m_nGrateQuantity = message.Long();
        if (m_nGrateQuantity < 2)
            m_nGrateQuantity = 2;
        auto *pA = core.Entity_GetAttributeClass(g_idInterface, "nodes");
        if (pA)
            pA = pA->GetAttributeClass(m_nodeName);
        if (pA)
        {
            m_nMinValue = pA->GetAttributeAsDword("minLimit", -1);
            m_nMaxValue = pA->GetAttributeAsDword("maxLimit", -1);
        }
    }
    break;
    case 2: // Set the slide to a specific value
    {
        SetNewValue(message.Long());
    }
    break;
    case 3: // Refresh a control without reporting a user change.
        SetNewValue(m_defaultDetent.quantize(message.Float(), m_nGrateQuantity), false);
        break;
    }

    return 0;
}

void CXI_SLIDELINE::LoadIni(INIFILE *ini1, const char *name1, INIFILE *ini2, const char *name2)
{
    int i;
    char param[255];

    m_idTexLine = -1;
    if (ReadIniString(ini1, name1, ini2, name2, "baseTexture", param, sizeof(param), ""))
        m_idTexLine = m_rs->TextureCreate(param);

    m_idTexSelLine = -1;
    if (ReadIniString(ini1, name1, ini2, name2, "selectTexture", param, sizeof(param), ""))
        m_idTexSelLine = m_rs->TextureCreate(param);

    m_idTexPointer = -1;
    if (ReadIniString(ini1, name1, ini2, name2, "pointerTexture", param, sizeof(param), ""))
        m_idTexPointer = m_rs->TextureCreate(param);

    m_idVBuf = m_rs->CreateVertexBuffer(XI_ONLYONETEX_FVF, 8 * sizeof(XI_ONLYONETEX_VERTEX), storm_render::usage::writeOnly);
    if (m_idVBuf == -1)
        throw std::runtime_error("can not create the vertex buffers");

    m_nPointerWidth = GetIniLong(ini1, name1, ini2, name2, "pointerWidth", 8);
    m_nPointerHeight = GetIniLong(ini1, name1, ini2, name2, "pointerHeight", m_rect.bottom - m_rect.top);

    m_nBaseLeft = GetIniLong(ini1, name1, ini2, name2, "baseLeft", 0);
    m_nPointerLeft = GetIniLong(ini1, name1, ini2, name2, "pointerLeft", 0);

    m_nGrateQuantity = GetIniLong(ini1, name1, ini2, name2, "pitchCounter", m_rect.right - m_rect.left);
    m_nSpeedSlide = GetIniLong(ini1, name1, ini2, name2, "speedSlide", 1);

    m_nCurValue = 0;
    auto *pA = core.Entity_GetAttributeClass(g_idInterface, "nodes");
    if (pA != nullptr)
        pA = pA->GetAttributeClass(m_nodeName);
    if (pA != nullptr)
    {
        m_defaultDetent.position = pA->GetAttributeAsFloat("defaultValue", -1.f);
        m_defaultDetent.radius = GetIniFloat(ini1, name1, ini2, name2, "defaultSnapRadius", 0.f);
        m_nCurValue = m_defaultDetent.quantize(pA->GetAttributeAsFloat("value", 0.f), m_nGrateQuantity);
    }
    m_nMinValue = m_nMaxValue = -1;
    if (pA)
    {
        m_nMinValue = pA->GetAttributeAsDword("minLimit", m_nMinValue);
        m_nMaxValue = pA->GetAttributeAsDword("maxLimit", m_nMaxValue);
    }

    m_dwDisableColor = GetIniARGB(ini1, name1, ini2, name2, "disablecolor", 0xA04C4C4C);

    auto *pv = static_cast<XI_ONLYONETEX_VERTEX *>(m_rs->LockVertexBuffer(m_idVBuf));
    if (pv)
    {
        for (i = 0; i < 8; i++)
            pv[i].pos.z = 1.f;

        pv[0].tu = pv[1].tu = pv[4].tu = pv[5].tu = 0.f;
        pv[2].tu = pv[3].tu = pv[6].tu = pv[7].tu = 1.f;
        pv[0].tv = pv[2].tv = pv[4].tv = pv[6].tv = 0.f;
        pv[1].tv = pv[3].tv = pv[5].tv = pv[7].tv = 1.f;

        pv[0].pos.x = pv[1].pos.x = static_cast<float>(m_rect.left);
        pv[2].pos.x = pv[3].pos.x = static_cast<float>(m_rect.right);
        pv[0].pos.y = pv[2].pos.y = static_cast<float>(m_rect.top);
        pv[1].pos.y = pv[3].pos.y = static_cast<float>(m_rect.bottom);

        const auto left = PointerLeftAt(m_nCurValue);

        pv[4].pos.x = pv[5].pos.x = left;
        pv[6].pos.x = pv[7].pos.x = left + m_nPointerWidth;
        pv[4].pos.y = pv[6].pos.y = static_cast<float>(m_rect.top + m_rect.bottom - m_nPointerHeight) / 2.f;
        pv[5].pos.y = pv[7].pos.y = static_cast<float>(m_rect.top + m_rect.bottom + m_nPointerHeight) / 2.f;

        m_rs->UnLockVertexBuffer(m_idVBuf);
    }

    m_bSelected = true;
}

void CXI_SLIDELINE::SetNewValue(int32_t newValue, bool notify)
{
    if (m_nMinValue >= 0 && newValue < m_nMinValue)
        newValue = m_nMinValue;
    if (m_nMaxValue >= 0 && newValue > m_nMaxValue)
        newValue = m_nMaxValue;
    if (newValue < 0 || m_nCurValue == newValue || newValue > m_nGrateQuantity)
        return;
    m_nCurValue = newValue;

    const auto left = PointerLeftAt(m_nCurValue);

    auto *pv = static_cast<XI_ONLYONETEX_VERTEX *>(m_rs->LockVertexBuffer(m_idVBuf));
    if (pv)
    {
        pv[4].pos.x = pv[5].pos.x = left;
        pv[6].pos.x = pv[7].pos.x = left + m_nPointerWidth;
        m_rs->UnLockVertexBuffer(m_idVBuf);
    }

    ATTRIBUTES *pA = core.Entity_GetAttributeClass(g_idInterface, "nodes");
    if (pA != nullptr)
        pA = pA->GetAttributeClass(m_nodeName);
    if (pA != nullptr)
        pA->SetAttributeUseFloat("value", static_cast<float>(m_nCurValue) / m_nGrateQuantity);
    if (notify)
        core.PostEvent("eSlideChange", 0, "slf", m_nodeName, m_nCurValue,
                       static_cast<float>(m_nCurValue) / m_nGrateQuantity);
}

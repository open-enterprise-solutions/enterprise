#include "metaScenarioObject.h"

// A sheet of checks, the first two done.
static const ibString s_scenario_svg = ibT("<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16' viewBox='0 0 16 16'><rect x='2.5' y='1.5' width='11' height='13' rx='1.5' fill='#FFFFFF' stroke='#5B7FA6'/><path d='M4.5 4.5 L5.5 5.5 L7 3.5 M4.5 8.5 L5.5 9.5 L7 7.5' fill='none' stroke='#2E9E5B' stroke-width='1.2'/><path d='M8.5 4.8 H11.5 M8.5 8.8 H11.5 M8.5 12.3 H11.5' stroke='#5B7FA6' stroke-width='1.1'/><circle cx='5.7' cy='12.2' r='1' fill='none' stroke='#9AA8B8'/></svg>");

ibPicture ibValueMetaObjectScenario::GetIcon() const
{
	return GetIconGroup();
}

ibPicture ibValueMetaObjectScenario::GetIconGroup()
{
	static const ibPicture picture = ibPicture::FromSvg(s_scenario_svg);

	return picture;
}

////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : value enum  
////////////////////////////////////////////////////////////////////////////

#include "controlEnum.h"


//add new enumeration
ENUM_TYPE_REGISTER(ibValueEnumOrient, "WindowOrient", enum_to_clsid("EN_WORI"));
ENUM_TYPE_REGISTER(ibValueEnumStretch, "WindowStretch", enum_to_clsid("EN_STRH"));
ENUM_TYPE_REGISTER(ibValueEnumSpacing, "LayoutSpacing", enum_to_clsid("EN_LTSP"));
ENUM_TYPE_REGISTER(ibValueEnumThroughAlign, "ThroughAlign", enum_to_clsid("EN_THAL"));
ENUM_TYPE_REGISTER(ibValueEnumOrientNotebookPage, "WindowOrientNotebookPage", enum_to_clsid("EN_WNKP"));
ENUM_TYPE_REGISTER(ibValueEnumHorizontalAlignment, "WindowHorizontalAlignment", enum_to_clsid("EN_WHGT"));
ENUM_TYPE_REGISTER(ibValueEnumVerticalAlignment, "WindowVerticalAlignment", enum_to_clsid("EN_WAGT"));
ENUM_TYPE_REGISTER(ibValueEnumTitleLocation, "TitleLocation", enum_to_clsid("EN_TILC"));
ENUM_TYPE_REGISTER(ibValueEnumPictureLocation, "PictureLocation", enum_to_clsid("EN_PCLC"));
ENUM_TYPE_REGISTER(ibValueEnumAutoFillLocation, "AutoFillLocation", enum_to_clsid("EN_AFLC"));
ENUM_TYPE_REGISTER(ibValueEnumButtonView, "ButtonView", enum_to_clsid("EN_BTVW"));
ENUM_TYPE_REGISTER(ibValueEnumFieldView, "FieldView", enum_to_clsid("EN_FDVW"));
ENUM_TYPE_REGISTER(ibValueEnumColumnView, "ColumnView", enum_to_clsid("EN_CLVW"));
ENUM_TYPE_REGISTER(ibValueEnumLayoutGrouping, "LayoutGrouping", enum_to_clsid("EN_LTGR"));
ENUM_TYPE_REGISTER(ibValueEnumLayoutAccent, "LayoutAccent", enum_to_clsid("EN_LTAC"));
ENUM_TYPE_REGISTER(ibValueEnumStaticView, "StaticView", enum_to_clsid("EN_STVW"));
ENUM_TYPE_REGISTER(ibValueEnumRepresentation, "Representation", enum_to_clsid("EN_RPRT"));
ENUM_TYPE_REGISTER(ibValueEnumQuickChoiceMode, "QuickChoiceMode", enum_to_clsid("EN_QCMO"));
ENUM_TYPE_REGISTER(ibValueEnumChoiceFoldersAndItems, "ChoiceFoldersAndItems", enum_to_clsid("EN_CFAI"));

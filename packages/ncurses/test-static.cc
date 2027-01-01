#include <cursesw.h>
int main()
{
	return NCursesWindow::NumberOfColors() < 1;
}
